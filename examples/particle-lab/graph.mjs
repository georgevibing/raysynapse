import {defaults, ranges, validate} from "./preset.mjs";

// A node has at most one typed output. Each input names its provider.
// Coordinates only affect layout. IDs survive edits, exports and rewiring.
export const kinds = Object.freeze({
  emitter: {name:"Emitter", tint:"#e9ac72", fields:["seed","rate","rain","lift","spread"]},
  forces: {name:"Forces", tint:"#72c1ee", fields:["gravity","wind"]},
  surface: {name:"Mesh", tint:"#72d9bd", fields:["contact","bounce","travel"]},
  burst: {name:"Burst", tint:"#f8a3c2", fields:["trigger","children","speed","duration"],
    ports:{next:"burst"}},
  simulate: {name:"Simulate", tint:"#b0a3ff", fields:[],
    ports:{source:"emitter",forces:"forces",mesh:"surface",events:"burst"}},
  appearance: {name:"Appearance", tint:"#edd178", fields:["color","start","mid","end"]},
  trail: {name:"Ribbon", tint:"#6ad0e0", fields:["trail"]},
  output: {name:"Output", tint:"#e4e6f4", fields:[],
    ports:{particles:"simulate",look:"appearance",ribbon:"trail"}}
});
export const limits = Object.freeze({...ranges,
  travel:[0,1.5,.01,"m"], speed:[.1,4,.1,"×"], duration:[.1,2,.01,"s"]
});
export const triggers=["auto","impact","death"];
const initial={...defaults, trigger:"auto", travel:0, speed:1, duration:.48};
export const maxNodes=32;
const bad=message=>{throw Error(message);};
const object=v=>!!v&&typeof v==="object"&&!Array.isArray(v);
function exact(v, keys, message){
  if(!object(v)||Object.keys(v).length!==keys.length||keys.some(k=>!Object.hasOwn(v,k))) bad(message);
}

export function validField(key,v) {
  if(key==="color") return typeof v==="string"&&/^#[a-f0-9]{6}$/i.test(v);
  if(key==="contact"||key==="rain") return typeof v==="boolean";
  if(key==="trigger") return triggers.includes(v);
  const [min,max,step]=limits[key];
  return Number.isFinite(v)&&v>=min&&v<=max&&Math.abs(v/step-Math.round(v/step))<=1e-6;
}

export function createNode(id,kind,x,y,links={},settings=initial){
  if(!Object.hasOwn(kinds,kind)) bad("Choose a supported node.");
  const values=Object.fromEntries(kinds[kind].fields.map(k=>[k,settings[k]??initial[k]]));
  return {id,kind,x,y,links,values};
}
export function fromPreset(settings=defaults){
  const n=(id,kind,x,y,links)=>createNode(id,kind,x,y,links,settings);
  return {version:2,nodes:[
    n(1,"emitter",24,18),n(2,"forces",24,90),n(3,"surface",24,162),n(4,"burst",24,234),
    n(5,"simulate",286,18,{source:1,forces:2,mesh:3,events:4}),
    n(6,"appearance",286,167),n(7,"trail",286,239),
    n(8,"output",548,95,{particles:5,look:6,ribbon:7})
  ]};
}

function indexGraph(graph){
  exact(graph,["version","nodes"],"Open a Particle Lab graph or recipe.");
  if(graph.version!==2||!Array.isArray(graph.nodes)||graph.nodes.length>maxNodes)
    bad("Use a version 2 graph with at most 32 nodes.");
  const nodes=new Map();
  let output;
  for(const n of graph.nodes){
    exact(n,["id","kind","x","y","links","values"],"Check the node data.");
    if(!Number.isSafeInteger(n.id)||n.id<1||n.id>65535||nodes.has(n.id)) bad("Each node needs its own positive ID.");
    if(typeof n.kind!=="string"||!Object.hasOwn(kinds,n.kind)||!object(n.links)) bad("Unknown node or wiring.");
    if(![n.x,n.y].every(p=>Number.isInteger(p)&&p>=0&&p<=4096)) bad("Node position outside the canvas.");
    exact(n.values,kinds[n.kind].fields,"Check the fields on "+n.kind+" "+n.id+".");
    for(const [key,value] of Object.entries(n.values))
      if(!validField(key,value)) bad("Check "+key+" on "+n.kind+" "+n.id+".");
    if(n.kind==="output"){
      if(output) bad("Use a single Output node.");
      output=n;
    }
    nodes.set(n.id,n);
  }
  if(!output) bad("The graph needs an Output node.");
  // Validate inactive branches too, so reconnecting one cannot reveal a hidden loop.
  const visiting=new Set(),depths=new Map();
  function visit(n){
    if(visiting.has(n.id)) bad("A connection cannot loop back to its source.");
    if(depths.has(n.id)) return depths.get(n.id);
    visiting.add(n.id);
    let depth=0;
    for(const [key,id] of Object.entries(n.links)){
      const provider=nodes.get(id), ports=kinds[n.kind].ports??{};
      if(!provider||!Object.hasOwn(ports,key)||ports[key]!==provider.kind)
        bad("Connect matching ports on "+n.kind+" "+n.id+".");
      depth=Math.max(depth,visit(provider));
    }
    if(n.kind==="burst"&&++depth>8) bad("A chain accepts up to eight burst generations.");
    visiting.delete(n.id);
    depths.set(n.id,depth);
    return depth;
  }
  for(const n of graph.nodes) visit(n);
  return {nodes,output};
}

export function loadGraph(data){
  if(data?.version===1) return fromPreset(validate(data));
  indexGraph(data);
  return structuredClone(data);
}

export function connect(graph,source,target,port) {
  const next=structuredClone(graph), node=next.nodes.find(n=>n.id===target);
  if(!node||!Object.hasOwn(kinds[node.kind].ports??{},port)) bad("Choose an input socket.");
  if(source===null) delete node.links[port];
  else node.links[port]=source;
  indexGraph(next);
  return next;
}

export function remove(graph,id){
  const node=graph.nodes.find(n=>n.id===id);
  if(!node||node.kind==="output") bad("Keep the Output node.");
  const next=structuredClone(graph);
  next.nodes=next.nodes.filter(n=>n.id!==id);
  for(const n of next.nodes)
    for(const [k,v] of Object.entries(n.links)) if(v===id) delete n.links[k];
  return next;
}

export function compile(graph){
  const {nodes,output}=indexGraph(graph);
  const active=new Set([output.id]);
  function input(n,key){
    const provider=nodes.get(n?.links[key]);
    if(provider) active.add(provider.id);
    return provider;
  }
  const sim=input(output,"particles");
  const source=input(sim,"source"), force=input(sim,"forces"), mesh=input(sim,"mesh");
  const look=input(output,"look"), ribbon=input(output,"ribbon"), first=input(sim,"events");
  const settings={...initial,rate:0,contact:false,children:0,trail:0,gravity:0,wind:0,
    color:"#ffffff",start:1,mid:1,end:1,chain:[]};
  const owners={};
  for(const n of [source,force,mesh,look,ribbon,first]){
    if(!n) continue;
    Object.assign(settings,n.values);
    for(const key of kinds[n.kind].fields) owners[key]=n.id;
  }
  for(let n=first; n&&n.values.children; n=input(n,"next")){
    const layer={...n.values};
    if(layer.trigger==="auto") layer.trigger=settings.contact?"impact":"death";
    settings.chain.push(layer);
  }
  return {settings,active,owners};
}
