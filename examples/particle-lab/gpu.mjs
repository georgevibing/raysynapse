import {createParticleBatch} from "./particles.mjs";
import {rgb} from "./preset.mjs";

// The renderer supplies simulation and ordering. The lab owns the sprite material.
const code = `
struct Particle { p:vec4f, v:vec4f, previous:vec4f, style:vec4f }
struct View { eye:vec4f, right:vec4f, up:vec4f, forward:vec4f, scale:vec4f, tint:vec4f }
@group(0) @binding(0) var<storage, read> pool:array<Particle>;
@group(0) @binding(1) var<storage, read> indices:array<vec2u>;
@group(0) @binding(2) var<uniform> camera:View;
struct Out {
  @builtin(position) clip:vec4f,
  @location(0) uv:vec2f,
  @location(1) color:vec4f,
}
@vertex fn vertex(@builtin(vertex_index) v:u32,@builtin(instance_index) index:u32)->Out {
  let uv = array<vec2f,6>(vec2f(-1,-1),vec2f(-1,1),vec2f(1,1),vec2f(1,1),vec2f(1,-1),vec2f(-1,-1))[v];
  let p = pool[indices[index].y];
  let t = clamp(p.p.w/p.v.w,0.,1.);
  let size = mix(mix(camera.scale.x,camera.scale.y,min(1.,t*2.)),camera.scale.z,max(0.,2.*t-1.));
  let d = p.p.xyz - camera.eye.xyz;
  let z = dot(d,camera.forward.xyz);
  let xy = vec2f(dot(d,camera.right.xyz),dot(d,camera.up.xyz))+uv*(p.previous.w*size*7.);
  let clip = vec4f(xy*vec2f(camera.right.w,camera.up.w),z-.05,z);
  let color = mix(camera.tint.rgb,vec3f(1),max(0.,.6-1.2*t));
  return Out(clip,uv,vec4f(color,1.-t*t));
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
    const batch = await createParticleBatch(device,{capacity,dt:1/60,interactions:true});
    const module = device.createShaderModule({code});
    const pipeline = await device.createRenderPipelineAsync({
      layout:"auto",vertex:{module,entryPoint:"vertex"},
      fragment:{module,entryPoint:"fragment",targets:[{format,
        blend:{color:{srcFactor:"one",dstFactor:"one"},alpha:{srcFactor:"one",dstFactor:"one"}}}]}
    });
    const view = device.createBuffer({size:96,usage:GPUBufferUsage.UNIFORM|GPUBufferUsage.COPY_DST});
    const group = device.createBindGroup({layout:pipeline.getBindGroupLayout(0),
      entries:[batch.pool,batch.order,view].map((buffer,binding)=>({binding,resource:{buffer}}))});
    device.lost.then(info=>{ if(info.reason!=="destroyed") onLoss(info.message); });
    return {
      reset(s) {
        if(s.contact && s.travel) throw Error("Moving mesh contacts require CPU mode.");
        const triangles=s.contact?new Float32Array([
          -4,0,-4,  0,.28,-4,  0,.28,4,
          -4,0,-4,  0,.28,4,  -4,0,4,
           0,.28,-4,  4,0,-4,  4,0,4,
           0,.28,-4,  4,0,4,  0,.28,4
        ]):new Float32Array();
        const chain=s.chain.map(({trigger,children,speed,duration},i)=>({
          trigger,count:children,seed:s.seed+i,minImpactSpeed:.35,radius:.009,
          velocity:[0,1.15*speed,0],variation:[speed,.75*speed,speed],
          lifetime:duration,style:[1,1,1,1]
        }));
        batch.setInteractions({triangles,chain,friction:.18});
      },
      dispose(){batch.dispose();view.destroy();context.unconfigure();device.destroy();},
      draw(s,c,steps,present){
        batch.run({steps,seed:s.seed,rate:s.rate/batch.roots,center:[0,s.rain?3.8:.34,0],
          spread:s.rain?[3,0,2]:[0,0,0],radius:.018,lifetime:s.rain ? .775 : 1.9,
          velocity:[0,(s.rain?-.8:.8)*s.lift,0],variation:[s.spread,.2*s.lift,s.spread],drag:.5,
          acceleration:[0,-s.gravity,0],wind:[s.wind,0,0],
          restitution:s.bounce,eye:c.eye,forward:c.forward,near:.05});
        if(!present) return;
        device.queue.writeBuffer(view,0,new Float32Array([...c.eye,0,...c.right,2*c.focal/c.w,
          ...c.up,2*c.focal/c.h,...c.forward,0,s.start,s.mid,s.end,0,...rgb(s.color),1]));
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
