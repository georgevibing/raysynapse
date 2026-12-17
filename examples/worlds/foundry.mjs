// Machined assemblies for Heliopause. Each stream describes a single
// radial sector in metres. Only the small rotor stream turns with the drive.
const tau = Math.PI * 2;
const add = (a,b) => a.map((v,i)=>v+b[i]);
const sub = (a,b) => a.map((v,i)=>v-b[i]);
const scale = (a,k) => a.map(v=>v*k);
const unit = a => scale(a,1/Math.hypot(...a));
const cross = ([x,y,z],[a,b,c]) => [y*c-z*b,z*a-x*c,x*b-y*a];
const normal = (a,b,c) => unit(cross(sub(b,a),sub(c,a)));
const [iron, brass, chrome, light, ceramic] = [0,1,2,3,4];

export function foundry() {
  const vertices = [], batches = [];
  let start = 0;
  function batch(sectors, rotation) {
    const end = vertices.length/7;
    batches.push({start, count:end-start, sectors, rotation});
    start = end;
  }
  function triangle(a,b,c,material) {
    const n = normal(a,b,c);
    vertices.push(...a,...n,material,...b,...n,material,...c,...n,material);
  }
  function quad(a,b,c,d,material) {
    triangle(a,b,c,material);
    triangle(a,c,d,material);
  }
  // Sweep consecutive sections. The two sides can have different taper,
  // so compute the bevel normals from the actual triangles.
  function skin(a,b,material) {
    for(let i=0;i<a.length;i++) {
      const j=(i+1)%a.length;
      quad(a[i],a[j],b[j],b[i],material);
    }
  }
  function cap(ring,p,material) {
    ring.forEach((v,i)=>triangle(v,ring[(i+1)%ring.length],p,material));
  }
  function shaft(a,b,r,material,sides=8) {
    const axis=unit(sub(b,a));
    const u=unit(cross(axis,Math.abs(axis[2])<0.92?[0,0,1]:[0,1,0]));
    const v=cross(axis,u);
    const rim=p=>Array.from({length:sides},(_,i)=>{
      const theta=tau*i/sides;
      return add(p,add(scale(u,r*Math.cos(theta)),scale(v,r*Math.sin(theta))));
    });
    const first=rim(a), last=rim(b);
    skin(first,last,material);
    cap(first,a,material);
    cap(last,b,material);
  }
  // Lathe a stepped, hollow or solid bearing about its local Z axis.
  // Across each turned strip interpolate the analytic surface normals.
  // Sharing only along the revolution preserves crisp lips and bolt seats.
  function lathe(x,y,profile,material,sides=64) {
    const axes=Array.from({length:sides},(_,i)=>[Math.cos(tau*i/sides),Math.sin(tau*i/sides)]);
    for(let k=1;k<profile.length;k++) {
      const [r,z]=profile[k-1], [s,h]=profile[k];
      const len=Math.hypot(s-r,h-z);
      const rim=([a,b],radius,height)=>[x+radius*a,y+radius*b,height,
        a*(h-z)/len,b*(h-z)/len,(r-s)/len,material];
      const first=axes.map(dir=>rim(dir,r,z)),last=axes.map(dir=>rim(dir,s,h));
      for(let i=0;i<sides;i++){
        const j=(i+1)%sides;
        vertices.push(...first[i],...first[j],...last[j],...first[i],...last[j],...last[i]);
      }
    }
  }
  function plate(x,y,z,w,h,d,m) {
    const bevel=Math.min(0.06,w*0.23,h*0.23,d*0.34);
    const loop=(dz,shrink)=>{
      const a=w/2-shrink,b=h/2-shrink,k=Math.min(a,b)*0.28;
      return [[-a+k,-b],[a-k,-b],[a,-b+k],[a,b-k],[a-k,b],[-a+k,b],[-a,b-k],[-a,-b+k]]
        .map(([dx,dy])=>[x+dx,y+dy,z+dz]);
    };
    const a=loop(0,0),b=loop(d-bevel,0),c=loop(d,bevel);
    skin(a,b,m);
    skin(b,c,m);
    cap(a,[x,y,z],iron);
    cap(c,[x,y,z+d],m);
  }
  function hub(x,y,z,r) {
    const shape=rows=>rows.map(([t,h])=>[t*r,z+r*h]);
    const sides=r>.45?80:32;
    lathe(x,y,shape([[.92,-.52],[.985,-.49],[1,-.46],[1,.064],[.98,.11],
      [.935,.177],[.91,.19],[.76,.19],[.71,.08],[.71,-.27]]),iron,sides);
    for(const z0 of [-.36,-.18,.003]){
      lathe(x,y,shape([[.99,z0],[1.019,z0+.014],[1.019,z0+.046],[.99,z0+.059]]),
        z0===-.18?brass:chrome,sides);
    }
    lathe(x,y,shape([[0.89,0.18],[0.89,0.25],[0.85,0.29],[0.76,0.29],[0.76,0.15]]),brass,sides);
    lathe(x,y,shape([[0.62,0],[0.62,0.2],[0.58,0.26],[0.51,0.26],[0.51,0.02]]),chrome,sides);
    shaft([x,y,z-r*0.48],[x,y,z+r*0.075],r*0.75,iron,sides);
    shaft([x,y,z],[x,y,z+r*0.32],r*0.415,brass,8);
    shaft([x,y,z+r*0.3],[x,y,z+r*0.37],r*0.26,ceramic,8);
    shaft([x,y,z+r*0.36],[x,y,z+r*0.4],r*0.135,light,20);
    for(let k=0;k<16;k++) {
      const a=tau*k/16,px=x+Math.cos(a)*r*0.932,py=y+Math.sin(a)*r*0.932;
      shaft([px,py,z],[px,py,z+r*0.185],r*.062,chrome,6);
      // Independent thrust rollers seated in the race between the rings.
      const ax=x+.69*r*Math.cos(a),ay=y+.69*r*Math.sin(a);
      shaft([ax,ay,z],[ax,ay,z+.18*r],.064*r,k%2 ? brass : chrome,8);
    }
  }
  function cable(a,b,c,r,material) {
    let last=a;
    for(let k=1;k<=18;k++) {
      const t=k/18;
      const p=add(add(scale(a,(1-t)**2),scale(b,2*t*(1-t))),scale(c,t*t));
      const lip=scale(unit(sub(p,last)),r*0.28);
      shaft(sub(last,lip),add(p,lip),r,material,6);
      last=p;
    }
  }

  // Clockwise drive. The three recessed coolant lines sit under paired
  // yokes. Their ends terminate inside the ring and central journal.
  plate(14.05,0,1.52,2.1,1.11,1.02,iron);
  plate(13.56,0,2.51,1.1,0.88,0.16,ceramic);
  for(const sign of [-1,1]) {
    const socket=[13.32,sign*0.48,2.73], pivot=[14.92,sign*0.64,2.85];
    shaft(add(socket,scale(sub(pivot,socket),0.53)),pivot,0.128,iron);
    shaft(socket,add(socket,scale(sub(pivot,socket),0.58)),0.089,chrome);
    plate(13.28,sign*0.42,2.35,0.29,0.32,0.54,brass);
    plate(14.92,sign*0.49,2.01,0.55,0.57,0.98,ceramic);
    for(const j of [0,1]) {
      cable([14.72,sign*0.55,2.68],[14.12,sign*(1.71+0.29*j),3.29],
        [13.02,sign*(0.78+0.23*j),1.25],0.054,j?iron:brass);
    }
  }
  for(const y of [-0.19,0,0.19]) shaft([13.14,y,2.68],[14.76,y,2.68],0.069,y?chrome:light);
  hub(14.89,0,2.89,0.63);
  batch(24,1);

  // The stationary heat exchanger. Vary the radial height, leave clear
  // air gaps between blades and bolt each return to a common spine.
  plate(19.2,0,2.48,3.8,1.38,1.04,iron);
  for(const sign of [-1,1]) {
    plate(19.1,sign*0.54,3.31,3.3,0.32,0.49,brass);
    for(let k=0;k<3;k++){
      const y=sign*(0.91+k*0.25);
      shaft([17.26,y,3.18],[20.79,y,3.18],.099,ceramic);
      shaft([18.52,y,3.18],[19.71,y,3.18],.12,k===1?light:brass);
      plate(18.14,y,2.36,0.17,0.27,1.02,iron);
      plate(20.24,y,2.48,0.19,0.27,0.94,iron);
    }
    for(const k of [0,1,2,3]) {
      const y=sign*(0.39+k*0.39);
      plate(21.22,y,1.18,2.2-0.39*k,0.21,1.78,ceramic);
      plate(21.42,y,2.93,1.68-0.33*k,0.135,0.12,brass);
    }
    cable([17.24,sign*0.35,2.81],[17.71,sign*1.52,4.76],[18.85,sign*0.19,3.57],0.051,chrome);
    shaft([19.88,sign*0.58,3.5],[21.06,sign*0.84,2.42],.105,iron);
  }
  hub(18.85,0,3.75,0.69);
  hub(20.22,0,3.6,0.43);
  batch(16,0);

  // A trussed crown bridges the clamps. The rods meet on shared
  // centre lines and form paired arcs in silhouette from the side.
  for(const z of [-1.52,1.52]){
    let prev,foot;
    for(let i=0;i<=12;i++) {
      const a=(i/12-.5)*tau/8;
      const point=r=>[Math.cos(a)*r,Math.sin(a)*r,z];
      const p=point(22.27+0.91*Math.cos(a*8));
      const q=point(21.31);
      shaft(q,p,.073,iron);
      if(i) {
        shaft(prev,p,.086,brass);
        shaft(i%2?p:prev,i%2?foot:q,.048,ceramic);
      }
      prev=p;
      foot=q;
    }
  }
  batch(8,0);
  // Columnar basalt collected at each needle, with broken ends at
  // different angles. Roots extend beneath the moving sand surface.
  let seed=931;
  const random=()=>((seed=(Math.imul(seed,1664525)+1013904223)>>>0)/4294967296);
  function shard(x,z,y,r,lean) {
    const n=5+Math.floor(random()*4);
    const az=tau*random(), dx=Math.cos(az)*lean, dz=Math.sin(az)*lean;
    const profile=Array.from({length:n},(_,i)=>{
      const a=i*tau/n+az;
      const radius=r*(.67+.55*random());
      return [radius*Math.cos(a),radius*Math.sin(a),(.51*random()+.91*Math.cos(a))*r];
    });
    const trace=(h,k)=>profile.map(([u,v,f])=>
      [x+u*k+dx*h, (y+2)*h-11+f*h, z+v*k+dz*h]);
    let prev=trace(0,1.33);
    const splits=.73+random()*.16;
    const color=random()>.3?5:6;
    for(const [h,k] of [[splits,.89],[splits+.012,.8],[splits+.018,.86],[.981,.72],[1,.59]]) {
      const row=trace(h,k);
      skin(prev,row,color);
      prev=row;
    }
    cap(prev,[x+dx,y-9+r*.19,z+dz],6);
  }
  for(const [x,z,height,r] of [[-20,39,10,.83],[18,31,5,.37],[25,22,7.3,.71],[5.4,56.9,4.12,.73],
      [-29,21,5,.53],[-24,15,4,.41],[-10,-18,3.8,.28],[-31,-10,8,.69],[-25,-9,4.7,.45]]) {
    for(let i=0;i<38;i++) {
      const a=i*2.399963,reach=r*(.74+Math.pow(i/10,1.63)*.42);
      const m=(.5+random()*.54)*Math.exp(-i*.095);
      const width=(.23+r*(.26+.71*m))*(.62+random()*.71);
      shard(x+reach*Math.sin(a),z+reach*Math.cos(a),height*m*.84+0.42*random()-.89,width,(.26+random()*.98)*m);
    }
    // Bronze collars trace the taper. Recessed seams sit between paired
    // bands. Four corner straps anchor the tapering conductor.
    const corners=h=>[[-1,-1],[1,-1],[1,1],[-1,1]].map(([u,v])=>
      [x+u*r*(1-h),h*height-9,z+v*r*(1-h)]);
    for(const h of [.31,.56,.81]) {
      const a=corners(h), b=corners(h+.025);
      for(let j=0;j<4;j++) {
        const k=(j+1)%4;
        shaft(a[j],a[k],.048,brass);
        shaft(b[j],b[k],.038,iron);
        shaft(a[j],b[j],.061,chrome);
        if(h<.8)shaft(a[j],corners(h+.25)[j],.029,brass,5);
      }
    }
  }
  // Surveyors' platforms at the two feet of the ring. Vertical jacks
  // carry the stair landings. Tie rods fan back to the drum housings.
  // Local Y is measured from the aperture, nine metres above the sand.
  for(const x of [-12.9,14.4]) {
    const sign=Math.sign(x);
    for(let i=-2;i<=2;i++) {
      const px=x+i*1.6,z=8.91-.18*Math.abs(i);
      const top=2.39-.17*Math.abs(i);
      const axle=[px,top-9,z-.91];
      const lift=h=>[px,h-9,z];
      shaft(lift(-1),lift(top),.193,iron,12);
      for(const h of [.43,.56,top-.56,top-.32]) {
        shaft(lift(h),lift(h+.078),.263,brass,12);
      }
      shaft(lift(.64),lift(top-.6),.2,chrome,12);
      shaft(axle,lift(top),.26,ceramic,16);
      hub(px,top-9,z+.08,.28);
      for(const offset of [-.24,.24]) {
        const a=[px+offset,top-9,z-.16];
        const b=[px+offset*.6-i*.41,-6.36,6.1];
        shaft(a,b,.083,brass);
        shaft(a,add(a,scale(sub(b,a),.4)),.112,iron);
      }
      if(i<2){
        const q=[px+1.6,2.39-.17*Math.abs(i+1)-9,8.91-.18*Math.abs(i+1)];
        cable(lift(top),[px+.8,top-9.83,z+.15],q,.037,iron);
      }
    }
    const px=x+sign*.68;
    plate(px,-6.01,6.94,1.81,1.06,.22,iron);
    for(let i=-3;i<=3;i++) {
      plate(px+i*.223,-6.01,7.15,.145,.83,.079,brass);
      plate(px+i*.223,-5.84,7.23,.045,.26,.014,light);
    }
    // Crushed basalt collects against the piers and rises along both cheeks.
    for(let i=0;i<62;i++) {
      const a=(i+.85*random())/62*Math.PI;
      const r=random()*.41+.14;
      const xz=[x+Math.cos(a)*(4.87+random()),5.54+Math.sin(a)*(3.45+random())];
      const shelf=.39+.46*random()+.21*Math.abs(Math.cos(a));
      shard(xz[0],xz[1],shelf,r,random()*.58);
    }
  }
  batch(1,0);
  return {vertices:new Float32Array(vertices),batches};
}
