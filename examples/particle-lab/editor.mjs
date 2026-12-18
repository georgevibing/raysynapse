import init from "./lab.js";
import {defaults, shower, ranges, rgb} from "./preset.mjs";
import {compile,fromPreset} from "./graph.mjs";
import {graphEditor} from "./canvas.mjs";
const $=id=>document.getElementById(id);
const initial=fromPreset();
let {settings,owners}=compile(initial);
let world, gpu, tick=0, lag=0, last=0, redraw=true, restart=true;
let playing=!matchMedia("(prefers-reduced-motion: reduce)").matches;
const view=$("view"), screen=$("cpu").getContext("2d",{willReadFrequently:true}), grid=$("grid").getContext("2d");
let width=0,height=0, scale=1, refresh=true, messageTimer;
function message(text) {
  $("message").textContent=text;
  $("message").hidden=false;
  clearTimeout(messageTimer);
  messageTimer=setTimeout(()=>$("message").hidden=true,7500);
}
function controls(id,labels) {
  for(const [key,name] of Object.entries(labels)){
    const label=document.createElement("label"), input=document.createElement("input"), output=document.createElement("output");
    const [min,max,step]=ranges[key];
    label.className="control";
    label.textContent=name;
    Object.assign(input,{type:"range",id:key,min,max,step});
    output.id=key+"Val";
    label.append(input,output);
    $(id).append(label);
  }
}
controls("emission",{rate:"Rate",lift:"Lift",spread:"Spread",gravity:"Gravity",wind:"Wind"});
controls("life",{start:"Birth",mid:"Midpoint",end:"End"});
controls("interaction",{bounce:"Bounce",children:"Children",trail:"Trail"});
const live=["color","start","mid","end"];
const graph=graphEditor(initial,(next,key,unchanged)=>{
  ({settings,owners}=next);
  if(!unchanged){
    if(!live.includes(key))restart=true;
    else if(world&&!gpu)appearance();
  }
  sync();
},message);
function sync(){
  for(const [key,[min,max,,unit]] of Object.entries(ranges)){
    const v=settings[key], input=$(key);
    input.disabled=!owners[key]||(key==="trail"&&!!gpu)||(key==="bounce"&&!settings.contact);
    input.value=v;
    if(key==="seed") continue;
    input.style.setProperty("--fill",100*(v-min)/(max-min)+"%");
    $(key+"Val").textContent=v+(unit==="s"?" ":"")+unit;
  }
  $("recipe").value=settings.rain?"rain":"point";
  $("lift").parentElement.firstChild.textContent=settings.rain?"Fall":"Lift";
  $("contact").checked=settings.contact;
  $("color").value=settings.color;
  document.documentElement.style.setProperty("--tone",settings.color);
  const pts=["start","mid","end"].map((k,i)=>[130*i,65-32.5*settings[k]]);
  const line="M"+pts.join("L");
  $("area").setAttribute("d",line+"L260,65H0Z");
  $("line").setAttribute("d",line);
  Array.from($("nodes").children).forEach((el,i)=>{
    el.setAttribute("cx",pts[i][0]);
    el.setAttribute("cy",pts[i][1]);
  });
  $("contact").disabled=!owners.contact;
  $("color").disabled=!owners.color;
  $("curve").classList.toggle("disabled",!owners.mid);
  const event=settings.chain[0]?.trigger;
  const eventHelp=event==="impact"&&!settings.contact?"Enable Mesh to trigger impacts. ":
    event?"Children spawn on "+event+". ":"";
  $("mode").textContent=!owners.rate?
    "Open Graph and connect Emitter to Simulate, then Simulate to Output.":
    gpu?"WebGPU approximates rate and lifetime. Use CPU for ribbons.":
    eventHelp+"Motion edits replay two seconds. Size and color update live.";
  $("cpu").hidden=!!gpu;
  $("gpu").hidden=!gpu;
  $("play").textContent=playing?"Pause":"Play";
  refresh=redraw=true;
}
function appearance(){
  const s=settings;
  world._style(s.start,s.mid,s.end,...rgb(s.color));
}
function reset(){
  const s=settings;
  tick=lag=0;
  if(gpu){
    try{gpu.reset(s);return;}
    catch(error){fallback(error.message);}
  }
  world._setup(s.seed,s.rate,s.lift,s.spread,s.gravity,s.wind,s.bounce,+s.contact,s.trail,s.rain,s.travel);
  s.chain.forEach(({children,trigger,speed,duration},i)=>{
    if(!world._layer(i,children,+(trigger==="impact"),speed,duration,s.gravity,s.seed+i))
      throw Error("Invalid burst layer "+(i+1));
  });
  appearance();
}
for(const key of [...Object.keys(ranges),"contact","color"]){
  const input=$(key);
  input.addEventListener(key==="seed"?"change":"input",()=>{
    const v=key==="color"?input.value:key==="contact"?input.checked:input.valueAsNumber;
    try{
      graph.edit(owners[key],key,v,input.type==="range"||input.type==="color");
    }catch(error){message(error.message);sync();}
  });
  input.addEventListener("change",graph.endEdit);
}
const chart=$("curve");
let moving;
function dragKey(e) {
  if(!owners.mid)return;
  const box=chart.getBoundingClientRect();
  if(e.type==="pointerdown"){
    chart.setPointerCapture(e.pointerId);
    moving=live[1+Math.max(0,Math.min(2,Math.round((e.clientX-box.left)*2/box.width)))];
  }
  if(moving&&chart.hasPointerCapture(e.pointerId)){
    $(moving).value=((box.bottom-e.clientY)*2/box.height).toFixed(2);
    $(moving).dispatchEvent(new Event("input"));
  }
}
chart.onpointerdown=chart.onpointermove=dragKey;
chart.onlostpointercapture=()=>{moving=null;graph.endEdit();};
function loadRecipe(){
  graph.load(fromPreset($("recipe").value==="rain"?shower:defaults));
}
$("recipe").onchange=loadRecipe;
$("reset").onclick=loadRecipe;
$("save").onclick=()=>{
  const link=document.createElement("a");
  link.download="particles-"+settings.seed+".json";
  link.href=URL.createObjectURL(new Blob([JSON.stringify(graph.data(),null,2)+"\n"],{type:"application/json"}));
  link.click();
  setTimeout(()=>URL.revokeObjectURL(link.href),1000);
};
$("load").onclick=()=>$("file").click();
$("file").onchange=async e=>{
  const file=e.target.files[0];
  e.target.value="";
  if(!file) return;
  try {
    if(file.size>32768) throw Error("Choose a graph of 32 KiB or less.");
    graph.load(JSON.parse(await file.text()));
  } catch(error){message("Import failed. "+error.message);}
};
function fallback(reason) {
  gpu?.dispose();
  gpu=null;
  $("backend").value="cpu";
  message("Using CPU. "+reason);
  restart=true;sync();
}
$("backend").onchange=async e=>{
  const select=e.target;
  select.disabled=true;
  try{
    if(select.value==="gpu"){
      const {createPreview}=await import("./gpu.mjs");
      gpu=await createPreview($("gpu"),fallback);
    }else{
      gpu?.dispose();
      gpu=null;
    }
  }catch(error){ fallback(error.message); }
  finally {select.disabled=false;restart=true;sync();}
};

// Orbit and flight use one projection for the wireframe, CPU geometry and GPU quads.
let yaw=.57,pitch=.32,distance=6.9,fly=null,drag=null;
const keys=new Set();
function camera() {
  const a=fly?.yaw??yaw,b=fly?.pitch??pitch;
  const x=Math.sin(a),z=Math.cos(a),s=Math.sin(b),c=Math.cos(b);
  const forward=[-x*c,-s,-z*c],right=[z,0,-x],up=[-x*s,c,-z*s];
  const eye=fly?.eye??forward.map((n,i)=>(i===1?1.25:0)-n*distance);
  const focal=Math.min(width*.92,height*1.35);
  function project(X,Y,Z){
    const dx=X-eye[0],dy=Y-eye[1],dz=Z-eye[2];
    const d=dx*forward[0]+dy*forward[1]+dz*forward[2];
    if(d<=.05) return null;
    const k=focal/d;
    return [width*.5+k*(dx*z-dz*x),height*.5-k*(dx*up[0]+dy*c+dz*up[2]),k];
  }
  return {eye,forward,right,up,focal,w:width,h:height,project};
}
function help(){
  const touch=matchMedia("(pointer:coarse),(max-width:820px)").matches;
  $("hint").textContent=touch&&!fly?"Swipe to orbit":fly?"WASD · Q/E rise or fall · Look with mouse · ` Exit":"Drag to orbit · Scroll to zoom · ` Fly";
  refresh=redraw=true;
}
$("home").onclick=()=>{yaw=.57;pitch=.32;distance=6.9;fly=null;help();};
view.onpointerdown=e=>{
  if(e.target.closest("button")) return;
  view.focus({preventScroll:true});
  view.setPointerCapture(e.pointerId);
  drag=[e.clientX,e.clientY];
};
view.onlostpointercapture=()=>drag=null;
view.onpointermove=e=>{
  if(!drag&&!fly) return;
  const dx=drag?e.clientX-drag[0]:e.movementX, dy=drag?e.clientY-drag[1]:e.movementY;
  if(drag) drag=[e.clientX,e.clientY];
  const clamp=n=>Math.min(1.5,Math.max(-1.5,n));
  if(fly){fly.yaw-=dx*.005;fly.pitch=clamp(fly.pitch+dy*.005);}
  else {yaw-=dx*.008;pitch=clamp(pitch+dy*.007);}
  refresh=redraw=true;
};
$("closer").onclick=()=>{distance=Math.max(1.6,distance*.78);refresh=redraw=true;};
$("farther").onclick=()=>{distance=Math.min(22,distance/.78);refresh=redraw=true;};
view.onwheel=e=>{
  if(fly) return;
  e.preventDefault();
  distance=Math.max(1.6,Math.min(22,distance*Math.exp(e.deltaY*.001)));
  refresh=redraw=true;
};
window.addEventListener("keydown",e=>{
  if(e.target.matches("input,select") || e.target.closest("#graph,#inspector") || e.ctrlKey || e.metaKey || e.altKey) return;
  if(e.code==="Backquote"&&!e.repeat){
    fly=fly?null:{eye:camera().eye,yaw,pitch};
    view.focus({preventScroll:true});help();
  }else if(e.code==="Space"&&!e.target.matches("button")){
    e.preventDefault();
    if(!e.repeat) $("play").click();
  }
  keys.add(e.code);
});
window.addEventListener("keyup",e=>keys.delete(e.code));
window.addEventListener("blur",()=>keys.clear());
function resize(){
  scale=Math.min(2,window.devicePixelRatio||1);
  width=Math.max(1,Math.round(view.clientWidth*scale));
  height=Math.max(1,Math.round(view.clientHeight*scale));
  help();
  // Setting the same canvas size clears it. ResizeObserver sends an initial
  // notification even when the paused frame already has the correct size.
  for(const el of document.querySelectorAll("canvas")){
    if(el.width!==width) el.width=width;
    if(el.height!==height) el.height=height;
  }
  refresh=redraw=true;
}
new ResizeObserver(resize).observe(view);
function floor({project}){
  grid.clearRect(0,0,width,height);
  const y=x=>settings.contact ? .28-.07*Math.abs(x)+(gpu?gpu.offset:world._offset()) : 0;
  const point=project(0,.34,0);
  if(point&&settings.rate&&!settings.rain){
    const [x0,y0,k]=point,r=Math.min(width,1.9*k);
    const glow=grid.createRadialGradient(x0,y0,0,x0,y0,r);
    glow.addColorStop(0,settings.color+"40"); glow.addColorStop(1,settings.color+"00");
    grid.fillStyle=glow;
    grid.fillRect(0,0,width,height);
  }
  function line(a,b,major){
    if(!a||!b) return;
    grid.strokeStyle=major?"#a4b7df40":"#9eb1e41b";
    grid.lineWidth=scale*.8;grid.beginPath();grid.moveTo(a[0],a[1]);grid.lineTo(b[0],b[1]);grid.stroke();
  }
  for(let i=-4;i<=4;i+=.5){
    line(project(i,y(i),-4),project(i,y(i),4),!(i%2));
    for(const j of [-4,4]) line(project(0,y(0),i),project(j,y(j),i),!(i%2));
  }
  if(settings.contact){
    for(const j of [-4,4])
      line(project(Math.min(0,j),y(Math.min(0,j)),-4),project(Math.max(0,j),y(Math.max(0,j)),4),false);
  }
}

const sprites=new Map();
function halo(color) {
  if(sprites.has(color)) return sprites.get(color);
  if(sprites.size>=128) sprites.clear();
  const tile=document.createElement("canvas");
  tile.width=tile.height=64;
  const ctx=tile.getContext("2d",{willReadFrequently:true});
  const g=ctx.createRadialGradient(32,32,0,32,32,32);
  g.addColorStop(0,"#fff9e6");g.addColorStop(.095,color);g.addColorStop(.18,color+"7a");
  g.addColorStop(.42,color+"1c");g.addColorStop(1,color+"00");
  ctx.fillStyle=g;ctx.fillRect(0,0,64,64);
  sprites.set(color,tile);
  return tile;
}
function paint(c){
  screen.clearRect(0,0,width,height);
  screen.globalCompositeOperation="lighter";
  const length=world._frame(...c.eye);
  const a=new Float32Array(world.HEAPU8.buffer,world._buffer(),length);
  function point(j){return c.project(a[j],a[j+1],a[j+2]);}
  const hex=v=>Math.min(255,Math.round(v**(1/2.2)*31)*8).toString(16).padStart(2,"0");
  for(let i=0;i<length;){
    const head=point(i), r=a[i+3], color="#"+hex(a[i+4])+hex(a[i+5])+hex(a[i+6]);
    const alpha=a[i+7], n=a[i+8];
    i+=9;
    if(head&&n){
      const tail=point(i);
      if(tail){
        screen.beginPath();
        let visible=true;
        for(let side=0;side<=1;side++){
          for(let j=0;j<n;j+=2){
            const q=point(i+(side?n-1-j:j)*3);
            if(!q){visible=false;break;}
            screen.lineTo(q[0],q[1]);
          }
        }
        if(visible){
          const gradient=screen.createLinearGradient(tail[0],tail[1],head[0],head[1]);
          gradient.addColorStop(0,color+"00");gradient.addColorStop(1,color);
          screen.fillStyle=gradient;screen.globalAlpha=alpha*.64;screen.fill();
        }
      }
    }
    i+=3*n;
    if(!head || r===0) continue;
    const [x,y,k]=head;
    const extent=r*7*k;
    screen.globalAlpha=alpha;
    screen.drawImage(halo(color),x-extent,y-extent,2*extent,2*extent);
  }
  screen.globalAlpha=1;
}
let single=false;
$("step").onclick=()=>{playing=false;single=true;sync();};
$("play").onclick=()=>{playing=!playing;sync();};
$("restart").onclick=()=>{if(world){restart=false;reset();refresh=redraw=true;}};
function loop(now){
  const dt=last?Math.min(.1,(now-last)/1000):0;
  last=now;
  if(fly&&keys.size){
    const {forward,right}=camera();
    const f=keys.has("KeyW")-keys.has("KeyS"), r=keys.has("KeyD")-keys.has("KeyA");
    fly.eye=fly.eye.map((x,i)=>x+dt*3*(forward[i]*f+right[i]*r+(i===1?keys.has("KeyE")-keys.has("KeyQ"):0)));
    refresh=redraw=true;
  }
  lag+=playing?dt*60:0;
  let steps=single?1:Math.floor(lag);
  lag=single?0:lag-steps;
  single=false;
  if(restart){reset();steps=120;restart=false;}
  if(steps||redraw){
    const c=camera();
    if(gpu){
      try{
        let remaining=steps;
        do {
          const n=Math.min(8,remaining);
          gpu.draw(settings,c,n,n===remaining);
          remaining-=n;
        }while(remaining);
        if(refresh||(steps&&settings.travel&&settings.contact))floor(c);
        refresh=redraw=false;
      }catch(error){fallback(error.message);}
    }else{
      for(let j=0;j<steps;j++) world._advance();
      if(refresh||(steps&&settings.travel&&settings.contact))floor(c);
      refresh=redraw=false;
      paint(c);
    }
    tick+=steps;
    $("time").textContent=(tick/60).toFixed(2)+" s";
    $("status").textContent=playing?"Live":"Paused";
    $("stats").textContent=gpu?"4,096 slots · GPU sorted":
      world._count()+" live · "+world._hits()+" hits"+(world._dropped()?" · "+world._dropped()+" dropped":"");
  }
  requestAnimationFrame(loop);
}
sync();
resize();
init().then(module=>{
  world=module;
  requestAnimationFrame(loop);
}).catch(error=>message("Could not load the particle runtime. Reload the page. "+error.message));
