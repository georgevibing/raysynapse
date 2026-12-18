import {test} from "node:test";
import assert from "node:assert/strict";
import {defaults,shower} from "./preset.mjs";
import {compile,connect,createNode,fromPreset,loadGraph,maxNodes,remove} from "./graph.mjs";

test("v1 recipes import as live v2 nodes with stable IDs and exact values",()=>{
  for(const old of [defaults,shower]){
    const graph=loadGraph(old);
    assert.equal(graph.version,2);
    const {settings,owners,active}=compile(graph);
    assert.equal(active.size,8);
    for(const [key,value] of Object.entries(old)){
      if(key==="version") continue;
      assert.equal(settings[key],value);
      assert.equal(graph.nodes.find(n=>n.id===owners[key]).values[key],value);
    }
    const restored=loadGraph(JSON.parse(JSON.stringify(graph)));
    assert.deepEqual(restored,graph);
    restored.nodes[0].values.rate=0;
    assert.equal(compile(graph).settings.rate,old.rate);
  }
  assert.throws(()=>loadGraph({...defaults,unknown:true}));
  assert.throws(()=>loadGraph({...defaults,color:"white"}));
});

test("rerouting and removing typed providers changes only the connected graph",()=>{
  const graph=fromPreset();
  graph.nodes.push(createNode(19,"emitter",23,400,{},shower));
  const rerouted=connect(graph,19,5,"source");
  const {settings,owners,active}=compile(rerouted);
  assert.equal(owners.rate,19);
  assert.equal(active.has(1),false);
  assert.equal(settings.rate,shower.rate);
  assert.equal(settings.color,defaults.color);
  assert.equal(compile(graph).settings.rate,defaults.rate);
  assert.equal(compile(remove(rerouted,19)).settings.rate,0);
  assert.equal(compile(connect(graph,null,5,"forces")).settings.gravity,0);
  assert.equal(compile(connect(graph,null,5,"forces")).settings.wind,0);
  assert.equal(compile(remove(graph,7)).settings.trail,0);
  assert.equal(compile(remove(graph,6)).settings.color,"#ffffff");
  assert.equal(compile(remove(graph,3)).settings.chain[0].trigger,"death");
  assert.equal(compile(remove(graph,4)).settings.chain.length,0);
  assert.equal(compile(remove(graph,5)).settings.rate,0);
  assert.throws(()=>remove(graph,8),/Output/);
});

test("two-hop simulation and event chains compile in link order independent of layout",()=>{
  let graph=fromPreset();
  const mesh=graph.nodes[2];
  mesh.values.travel=.7;
  const follow=createNode(55,"burst",22,350);
  follow.values.trigger="death";
  follow.values.speed=3;
  graph.nodes.push(follow);
  graph.nodes.reverse();
  graph=connect(graph,55,4,"next");
  const {settings}=compile(graph);
  assert.deepEqual(settings.chain.map(r=>r.trigger),["impact","death"]);
  assert.equal(settings.chain[1].speed,3);
  assert.equal(settings.travel,.7);
  const swap=createNode(65,"simulate",32,430,{source:1});
  graph.nodes.push(swap);
  const result=compile(connect(graph,65,8,"particles"));
  assert.equal(result.settings.chain.length,0);
  assert.equal(result.settings.contact,false);
  assert.equal(result.settings.gravity,0);
  assert.equal(result.settings.rate,defaults.rate);
  assert.deepEqual([...result.active].sort(),[1,6,65,7,8]);
  graph.nodes.find(n=>n.id===4).values.children=0;
  assert.equal(compile(graph).settings.chain.length,0);
  assert.equal(compile(graph).active.has(55),false);
});

test("mismatched and cyclic wires fail without partial changes, even when detached",()=>{
  const graph=fromPreset(), baseline=structuredClone(graph);
  for(const values of [[2,5,"source"],[19,5,"source"],[3,7,"source"],[4,4,"next"],[5,8,"__proto__"]])
    assert.throws(()=>connect(graph,...values));
  assert.deepEqual(graph,baseline);
  graph.nodes.push(createNode(9,"burst",0,0,{next:10}),createNode(10,"burst",0,0,{next:9}));
  assert.throws(()=>loadGraph(graph),/loop/);
  assert.throws(()=>connect(graph,9,5,"events"),/loop/);
});

test("bounded graph loading rejects malformed data, deep trees and unsupported values",()=>{
  const bad=[
    g=>g.version=3,
    g=>g.nodes=[],
    g=>g.nodes[1].id=1,
    g=>g.nodes[0].x=1.5,
    g=>g.nodes[0].y=Infinity,
    g=>g.nodes[0].kind="__proto__",
    g=>g.nodes[4].links.source="1",
    g=>g.nodes[4].links=JSON.parse('{"__proto__":1}'),
    g=>g.nodes[3].values.trigger="spawn",
    g=>g.nodes[1].values.wind=NaN,
    g=>g.nodes[2].values.travel=1.51,
    g=>g.nodes[3].values.duration=.005,
    g=>g.nodes[3].values.children=6,
    g=>g.nodes[0].values.rate=8.5,
    g=>g.nodes[0].values.extra=1,
    g=>g.nodes.push(createNode(42,"output",0,0)),
    g=>g.nodes.push(...Array.from({length:maxNodes},(_,i)=>createNode(i+9,"forces",0,0)))
  ];
  for(const change of bad){
    const graph=fromPreset();
    change(graph);
    assert.throws(()=>loadGraph(graph),change.toString());
  }
  const graph=fromPreset();
  let head=4;
  for(let id=10;id<=16;id++){
    graph.nodes.push(createNode(id,"burst",0,0,{next:head}));
    head=id;
  }
  graph.nodes[4].links.events=head;
  assert.equal(compile(graph).settings.chain.length,8);
  graph.nodes.push(createNode(17,"burst",0,0,{next:head}));
  assert.throws(()=>loadGraph(graph),/eight/);
});
