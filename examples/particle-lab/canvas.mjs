import {compile,connect,createNode,kinds,limits,loadGraph,maxNodes,remove,triggers} from "./graph.mjs";

const $=id=>document.getElementById(id);
const names={
  seed:"Seed",rate:"Rate",rain:"Rain",lift:"Speed",spread:"Spread",gravity:"Gravity",wind:"Wind",
  bounce:"Bounce",contact:"Contact",travel:"Travel",trigger:"Trigger",children:"Children",speed:"Speed",
  duration:"Lifetime",color:"Color",start:"Birth",mid:"Midpoint",end:"End",trail:"Length"
};
const notes={
  emitter:"Launch from one point or turn on Rain to drop particles from four lines.",
  forces:"Wind acts through drag. Disconnect this node for zero gravity and wind.",
  surface:"Travel moves the mesh vertically. A moving mesh uses CPU simulation.",
  burst:"Auto follows contact on a mesh or death without one. Connect another Burst to Next for a second generation.",
  simulate:"Connect an Emitter to Source to begin. Add a mesh, forces or bursts in any order.",
  appearance:"Size scales from birth to death. Adjust the curve directly in the quick controls.",
  trail:"Each primary leaves a ribbon for this many seconds. Available in CPU mode.",
  output:"Route a simulation here to preview it. Connect an appearance and ribbon to style the result."
};
function caption({kind,values:v}){
  switch(kind){
    case "emitter":return (v.rain?"Rain":"Point")+" · "+v.rate+"/s";
    case "forces":return "Gravity "+v.gravity+" · Wind "+v.wind;
    case "surface":return !v.contact?"Off":v.travel?"Travel "+v.travel+" m":"Static · "+v.bounce+" bounce";
    case "burst":return v.children+" × "+v.trigger;
    case "appearance":return v.color+" · "+v.start+"×";
    case "trail":return v.trail+" s";
    default:return "";
  }
}
function make(tag,cls,text=""){
  const el=document.createElement(tag);
  el.className=cls;el.textContent=text;
  return el;
}
function button(cls,text,title,handler){
  const el=make("button",cls,text);
  el.title=title;el.setAttribute("aria-label",title);el.onclick=handler;
  return el;
}
function placement(nodes,kind,arrange=false){
  const base=kind==="output"?2:["simulate","appearance","trail"].includes(kind)?1:0;
  let y=base===2?95:18;
  for(let col=base;col<=15;col++){
    const x=24+262*col;
    const h=k=>({simulate:149,output:130,burst:91}[k]??72);
    while(y<=4096){
      const other=nodes.find(n=>Math.abs(x-n.x)<200 && y<n.y+h(n.kind) && y+h(kind)>n.y);
      if(!other)return {x,y};
      y=other.y+h(other.kind);
      if(!arrange&&y>250)break;
    }
    y=18;
  }
  return {x:24,y:18};
}
const scene=$("surface"), cards=$("cards"), guide=$("guide");
const clamp=v=>Math.min(4096,Math.max(0,Math.round(v)));
const socket=id=>$("card"+id).querySelector(".outlet");
const inlet=(id,key)=>$("card"+id).querySelector('[data-port="'+key+'"]');
const panTo=id=>$("card"+id)?.scrollIntoView({block:"nearest",inline:"nearest"});

export function graphEditor(initial,onChange,message){
  let graph=initial, selected=1, pending=null, group=null, fit=false;
  const before=[], after=[];
  const node=id=>graph.nodes.find(n=>n.id===id);
  const title=n=>kinds[n.kind].name+" "+n.id;
  const open=()=>!$("graph").hidden;
  function history(){
    $("undo").disabled=!before.length;
    $("redo").disabled=!after.length;
  }
  function apply(next,{key,layout=false,continuous=false,record=true,restart=false}={}){
    const resolved=compile(next);
    const unchanged=!restart&&JSON.stringify(resolved.settings)===JSON.stringify(compile(graph).settings);
    if(record){
      if(!continuous||group!==continuous){
        before.push(graph);
        if(before.length>64)before.shift();
      }
      after.length=0;
    }
    group=continuous;
    graph=next;
    history();
    if(!node(selected))selected=graph.nodes[0].id;
    if(!layout)onChange(resolved,key,unchanged);
    if(!open())return;
    if(key){
      const n=node(selected);
      $("card"+selected).querySelector(".description").textContent=caption(n);
      highlight(resolved.active);
    }else draw();
  }
  function replay(source,dest){
    if(!source.length)return;
    dest.push(graph);
    apply(source.pop(),{record:false});
  }
  $("undo").onclick=()=>replay(before,after);
  $("redo").onclick=()=>replay(after,before);
  function edit(id,key,value,continuous=false){
    const next=structuredClone(graph);
    const n=next.nodes.find(n=>n.id===id);
    if(!n)return;
    n.values[key]=value;
    apply(next,{key,continuous:continuous?id+"-"+key:false});
  }
  function highlight(active){
    for(const n of graph.nodes){
      const card=$("card"+n.id);
      card.classList.toggle("inactive",!active.has(n.id));
      card.classList.toggle("selected",n.id===selected);
      card.querySelector(".handle").setAttribute("aria-pressed",n.id===selected);
    }
    $("reach").textContent=active.has(selected)?"In use":"Disconnected";
    const warning=$("inspector").querySelector(".warning");
    if(warning)warning.hidden=node(selected).values.trigger!=="impact"||compile(graph).settings.contact;
  }
  function field(n,key){
    const select=key==="trigger";
    const input=make(select?"select":"input","");
    const label=make("label","row",names[key]);
    const v=n.values[key];
    input.id="edit-"+key;
    label.append(input);
    let readout;
    if(select) for(const t of triggers)input.add(new Option(t,t));
    else if(typeof v==="boolean")input.type="checkbox";
    else if(key==="color")input.type="color";
    else{
      const [min,max,step]=limits[key];
      Object.assign(input,{type:key==="seed"?"number":"range",min,max,step});
      if(key!=="seed"){
        label.className="control";
        readout=make("output","");
        label.append(readout);
      }
    }
    function display(){
      if(typeof v==="boolean")input.checked=n.values[key];
      else input.value=n.values[key];
      if(readout){
        const [min,max,,unit]=limits[key];
        readout.textContent=input.value+unit;
        input.style.setProperty("--fill",100*(input.value-min)/(max-min)+"%");
      }
    }
    display();
    input.addEventListener(key==="seed"?"change":"input",()=>{
      const value=typeof v==="boolean"?input.checked:typeof v==="number"?input.valueAsNumber:input.value;
      try{edit(n.id,key,value,input.type==="range"||input.type==="color");}
      catch(e){message(e.message);}
      n=node(n.id);
      display();
    });
    input.onchange=()=>group=null;
    return label;
  }
  function choose(id){
    selected=id;
    const n=node(id), info=kinds[n.kind], panel=$("inspector");
    const head=make("div","row"), state=make("span","");
    state.id="reach";
    const name=make("h2","",title(n));
    name.style.color=info.tint;
    head.append(name,state);
    panel.replaceChildren(head,make("p","note",notes[n.kind]),...info.fields.map(k=>field(n,k)));
    if(n.kind!=="output"){
      const actions=make("div","actions");
      const copy=button("copy","Duplicate","Duplicate "+title(n),()=>add(n.kind,n));
      copy.disabled=graph.nodes.length>=maxNodes;
      actions.append(copy,button("delete","Remove","Remove "+title(n),()=>apply(remove(graph,id))));
      panel.append(actions);
    }
    if(n.kind==="burst")panel.append(make("p","warning","Impact needs an active mesh. Connect Mesh to Simulate or choose death."));
    const help=make("div","help");
    help.append(make("h2","","Wiring"),make("p","","Select a right socket, then a matching input. Use × to disconnect. Press Escape to cancel."),
      make("p","","Drag a title to move it or focus it and use the arrow keys. Close Graph for quick controls."));
    panel.append(help);
    highlight(compile(graph).active);
  }
  function extent(){
    scene.style.width=Math.max(746,...graph.nodes.map(n=>n.x+198))+"px";
    scene.style.height=Math.max(324,...graph.nodes.map(n=>n.y+$("card"+n.id).offsetHeight+20))+"px";
    scaleToFit();
  }
  function scaleToFit(){
    if(!open())return;
    const board=$("board");
    const factor=Math.max(.04,Math.min(1,(board.clientWidth-4)/scene.offsetWidth,(board.clientHeight-4)/scene.offsetHeight));
    scene.style.zoom=fit?factor:1;
    scene.style.top=Math.max(0,(board.clientHeight/(fit?factor:1)-scene.offsetHeight)/2)+"px";
    $("fit").setAttribute("aria-pressed",fit);
    $("fit").textContent=fit?"1:1":"Fit";
    $("fit").title=fit?"Return to full size":"Fit all nodes in the graph";
  }
  $("fit").onclick=()=>{fit=!fit;scaleToFit();wires();};
  new ResizeObserver(()=>{if(open()){scaleToFit();wires();}}).observe($("board"));
  function scale(){return scene.getBoundingClientRect().width/scene.offsetWidth;}
  function point(el){
    const rect=el.getBoundingClientRect(), box=scene.getBoundingClientRect(), zoom=scale();
    return [(rect.left+rect.width/2-box.left)/zoom,(rect.top+rect.height/2-box.top)/zoom];
  }
  function wires(preview){
    const svg=$("wires");
    svg.replaceChildren();
    function line(id,[x,y],ghost=false){
      const [u,v]=point(socket(id)), bend=Math.max(32,Math.abs(u-x)*.47);
      const path=document.createElementNS(svg.namespaceURI,"path");
      let d="M"+u+","+v;
      if(!ghost&&x<u){
        // Run return wires below the visible cards so sockets and labels stay clear.
        const bottom=Math.max(...Array.from(cards.children,c=>c.offsetTop+c.offsetHeight))+10;
        d+="h9 q8,0 8,8 V"+(bottom-8)+" q0,8 -8,8 H"+(x-9)+" q-8,0 -8,-8 V"+(y+8)+" q0,-8 8,-8 H"+x;
      }else d+="C"+(u+bend)+","+v+" "+(x-bend)+","+y+" "+x+","+y;
      path.setAttribute("d",d);
      path.setAttribute("stroke",kinds[node(id).kind].tint);
      if(ghost)path.setAttribute("stroke-dasharray","5 4");
      svg.append(path);
    }
    for(const n of graph.nodes)
      for(const [key,id] of Object.entries(n.links))line(id,point(inlet(n.id,key)));
    if(preview&&pending)line(pending,preview,true);
  }
  function arm(id){
    pending=id;
    guide.textContent=id?"Connecting "+title(node(id))+" · Esc cancels":"Select two matching ports to connect";
    for(const el of cards.querySelectorAll(".port")){
      el.classList.toggle("ready",!!id&&el.dataset.kind===node(id).kind&&+el.dataset.id!==id);
      el.classList.toggle("pending",!!id&&el===socket(id));
    }
  }
  function attach(id,key){
    if(!pending){
      choose(id);
      guide.textContent="Start at the right socket of a "+kinds[kinds[node(id).kind].ports[key]].name+" node";
      return;
    }
    try{
      const next=connect(graph,pending,id,key);
      apply(next);
      inlet(id,key).focus({preventScroll:true});
    }catch(error){message(error.message);arm(null);}
  }
  function outlet(n){
    // A click arms the output. A drag also previews the cable and can drop on an input.
    let moved=false;
    const el=button("port outlet","","Connect "+title(n),e=>{
      if(!moved||!e.detail)arm(pending===n.id?null:n.id);
      moved=false;
    });
    el.onpointerdown=e=>{
      if(e.button)return;
      moved=false;
      el.setPointerCapture(e.pointerId);
      const {clientX:x,clientY:y}=e;
      el.onpointermove=p=>{
        if(!el.hasPointerCapture(p.pointerId)||(!moved&&Math.hypot(p.clientX-x,p.clientY-y)<5))return;
        if(!moved)arm(n.id);
        moved=true;
        const b=scene.getBoundingClientRect();
        wires([(p.clientX-b.left)/scale(),(p.clientY-b.top)/scale()]);
      };
    };
    el.onpointerup=e=>{
      if(!moved)return;
      const to=document.elementFromPoint(e.clientX,e.clientY)?.closest("[data-port]");
      if(to)attach(+to.dataset.id,to.dataset.port);
      else arm(null);
      wires();
    };
    el.onpointercancel=()=>{arm(null);wires();};
    return el;
  }
  function position(card,x,y){
    card.style.left=x+"px";
    card.style.top=y+"px";
  }
  function cardFor(n){
    const info=kinds[n.kind], card=make("div","node");
    card.id="card"+n.id;
    card.style.setProperty("--tint",info.tint);
    position(card,n.x,n.y);
    const handle=button("handle",info.name,"Edit "+title(n),()=>choose(n.id));
    handle.append(make("span","serial","#"+n.id));
    card.append(handle);
    if(info.fields.length)card.append(make("div","description",caption(n)));
    if(n.kind!=="output")card.append(outlet(n));
    function move(x,y){
      const next=structuredClone(graph);
      Object.assign(next.nodes.find(m=>m.id===n.id),{x:clamp(x),y:clamp(y)});
      apply(next,{layout:true});
    }
    handle.onkeydown=e=>{
      const dir={ArrowUp:[0,-1],ArrowDown:[0,1],ArrowLeft:[-1,0],ArrowRight:[1,0]}[e.key];
      if(!dir)return;
      e.preventDefault();
      selected=n.id;
      move(n.x+dir[0]*12,n.y+dir[1]*12);
      $("card"+n.id).querySelector(".handle").focus();
    };
    handle.onpointerdown=e=>{
      if(e.button)return;
      choose(n.id);
      handle.setPointerCapture(e.pointerId);
      const z=scale(),dx=e.clientX/z-n.x,dy=e.clientY/z-n.y;
      handle.onpointermove=p=>{
        if(!handle.hasPointerCapture(p.pointerId))return;
        position(card,clamp(p.clientX/z-dx),clamp(p.clientY/z-dy));
        wires();
      };
      handle.onpointerup=p=>{
        if(card.offsetLeft!==n.x||card.offsetTop!==n.y)move(card.offsetLeft,card.offsetTop);
      };
      handle.onpointercancel=()=>{position(card,n.x,n.y);wires();};
    };
    for(const [key,kind] of Object.entries(info.ports??{})){
      const row=make("div","socket"), id=n.links[key];
      const input=button("port inlet"+(id?" filled":""),"","Connect "+kinds[kind].name+" to "+title(n)+" "+key,()=>attach(n.id,key));
      Object.assign(input.dataset,{kind,port:key,id:n.id});
      input.style.setProperty("--tint",kinds[kind].tint);
      row.append(input,make("span","",key));
      if(id)row.append(button("cut","×","Disconnect "+key+" from "+title(n),()=>apply(connect(graph,null,n.id,key))));
      card.append(row);
    }
    return card;
  }
  function draw(){
    cards.replaceChildren(...graph.nodes.map(cardFor));
    choose(selected);
    $("insert").disabled=graph.nodes.length>=maxNodes;
    history();arm(null);extent();wires();
  }
  function toggle(){
    const visible=!open();
    $("graphToggle").setAttribute("aria-expanded",visible);
    $("graph").hidden=$("inspector").hidden=!visible;
    $("quick").hidden=visible;
    document.body.classList.toggle("graph-open",visible);
    document.querySelector("aside").scrollTop=0;
    if(visible)draw();
  }
  $("graphToggle").onclick=toggle;
  window.addEventListener("keydown",e=>{
    if(!open())return;
    if(e.key==="Escape"){arm(null);wires();}
    if((e.metaKey||e.ctrlKey)&&e.key.toLowerCase()==="z"&&!e.target.matches("input")){
      e.preventDefault();
      $(e.shiftKey?"redo":"undo").click();
    }
  });
  for(const [k,v] of Object.entries(kinds))if(k!=="output")$("insert").add(new Option(v.name,k));
  function add(kind,source){
    let id=1;while(node(id))id++;
    const {x,y}=placement(graph.nodes,kind);
    const n=createNode(id,kind,x,y,{...source?.links},source?.values);
    selected=id;
    apply({...graph,nodes:[...graph.nodes,n]});
    panTo(id);
  }
  $("insert").onchange=e=>{
    const kind=e.target.value;
    e.target.value="";
    if(kind)add(kind);
  };
  $("arrange").onclick=()=>{
    const nodes=[];
    for(const n of graph.nodes)nodes.push({...n,...placement(nodes,n.kind,true)});
    apply({...graph,nodes},{layout:true});
    panTo(selected);
  };
  return {
    data:()=>graph,edit,
    load(data){apply(loadGraph(data),{restart:true});},
    endEdit(){group=null;}
  };
}
