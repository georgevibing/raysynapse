import {createParticleBatch,packParticleCurve} from "./particles.mjs";
import {rgb} from "./preset.mjs";

// The renderer supplies simulation and ordering. The lab owns the sprite material.
const code = `
struct Out {
  @builtin(position) clip:vec4f,
  @location(0) uv:vec2f,
  @location(1) color:vec4f,
}
@fragment fn fragment(p:Out)->@location(0) vec4f {
  let q=dot(p.uv,p.uv);
  let glow = 1.2*exp(-65.*q)+.35*exp(-14.*q)+.065*exp(-4.*q);
  return vec4f(pow(p.color.rgb,vec3f(1./2.2))*glow*p.color.a,glow*p.color.a);
}`;

export async function createPreview(canvas,onLoss) {
  const adapter = await navigator.gpu?.requestAdapter({powerPreference:"high-performance"});
  if(!adapter) throw Error("No WebGPU adapter available.");
  const device = await adapter.requestDevice();
  const context = canvas.getContext("webgpu");
  const format = navigator.gpu.getPreferredCanvasFormat();
  const capacity=4096;
  try {
    context.configure({device,format,alphaMode:"premultiplied"});
    const batch = await createParticleBatch(device,{capacity,dt:1/60,interactions:true,moving:true,maxTriangles:4});
    // Same four triangles and oscillation as the CPU preview. Keep two
    // poses so uploading the next tick cannot modify the previous input.
    const corners = new Float32Array([
      -4,0,-4,  0,.28,-4,  0,.28,4,
      -4,0,-4,  0,.28,4,  -4,0,4,
       0,.28,-4,  4,0,-4,  4,0,4,
       0,.28,-4,  4,0,4,  0,.28,4
    ]);
    let prior=corners.slice(),next=corners.slice(),offset=0;
    const source=await fetch(new URL("labVertex.wgsl",import.meta.url));
    if(!source.ok) throw Error("Cannot load labVertex.wgsl. Rebuild the lab player.");
    const vertex=device.createShaderModule({code:await source.text()});
    const module=device.createShaderModule({code});
    const pipeline = await device.createRenderPipelineAsync({
      layout:"auto",vertex:{module:vertex,entryPoint:"labVertex"},
      fragment:{module,entryPoint:"fragment",targets:[{format,
        blend:{color:{srcFactor:"one",dstFactor:"one"},alpha:{srcFactor:"one",dstFactor:"one"}}}]}
    });
    let appearance;
    const view = device.createBuffer({size:64+packParticleCurve().byteLength,usage:GPUBufferUsage.UNIFORM|GPUBufferUsage.COPY_DST});
    const group = device.createBindGroup({layout:pipeline.getBindGroupLayout(0),
      entries:[batch.pool,batch.order,view].map((buffer,binding)=>({binding,resource:{buffer}}))});
    device.lost.then(info=>{ if(info.reason!=="destroyed") onLoss(info.message); });
    return {
      reset(s) {
        offset=0;
        prior.set(corners);
        const triangles=s.contact?corners:[];
        const chain=s.chain.map(({trigger,children,speed,duration},i)=>({
          trigger,count:children,seed:s.seed+i,minImpactSpeed:.35,radius:.009,
          velocity:[0,1.15*speed,0],variation:[speed,.75*speed,speed],
          lifetime:duration,style:[1,1,1,1]
        }));
        batch.setInteractions({triangles,chain,friction:.18});
      },
      dispose(){batch.dispose();view.destroy();context.unconfigure();device.destroy();},
      get offset(){return offset;},
      draw(s,c,steps,present){
        const input={steps,seed:s.seed,rate:s.rate/batch.roots,center:[0,s.rain?3.8:.34,0],
          spread:s.rain?[3,0,2]:[0,0,0],radius:.018,lifetime:s.rain ? .775 : 1.9,
          velocity:[0,(s.rain?-.8:.8)*s.lift,0],variation:[s.spread,.2*s.lift,s.spread],drag:.5,
          acceleration:[0,-s.gravity,0],wind:[s.wind,0,0],
          restitution:s.bounce,eye:c.eye,forward:c.forward,near:.05};
        if(steps && s.contact && s.travel){
          input.steps=1;
          for(let i=0;i<steps;i++){
            const phase=((batch.tick+1)%171)*(2*Math.PI/171);
            offset=.5*s.travel*(Math.cos(phase)-1);
            for(let j=1;j<corners.length;j+=3) next[j]=corners[j]+offset;
            batch.setMovingCollider(prior,next);
            batch.run(input);
            [prior,next]=[next,prior];
          }
        }else batch.run(input);
        if(!present) return;
        device.queue.writeBuffer(view,0,new Float32Array([...c.eye,0,...c.right,2*c.focal/c.w,
          ...c.up,2*c.focal/c.h,...c.forward,0]));
        const key=[s.start,s.mid,s.end,s.color].join("/");
        if(key!==appearance){
          // Same linear RGB, straight alpha and size keys as lab.cpp.
          const tint=rgb(s.color);
          device.queue.writeBuffer(view,64,packParticleCurve([
            {time:0,scale:s.start,color:[...tint.map(x=>.4*x+.6),1]},
            {time:.5,scale:s.mid,color:[...tint,.86]},
            {time:1,scale:s.end,color:[...tint,.04]}
          ]));
          appearance=key;
        }
        const commands=device.createCommandEncoder();
        const pass=commands.beginRenderPass({colorAttachments:[{view:context.getCurrentTexture().createView(),
          clearValue:[0,0,0,0],loadOp:"clear",storeOp:"store"}]});
        pass.setPipeline(pipeline);
        pass.setBindGroup(0,group);
        batch.draw(pass);
        pass.end();
        device.queue.submit([commands.finish()]);
      }
    };
  } catch(e) { context?.unconfigure();device.destroy();throw e; }
}
