import test from "node:test";
import assert from "node:assert/strict";
import {defaults,validate,rgb} from "./preset.mjs";

test("versioned recipe roundtrip and dark RGB",()=>{
  assert.deepEqual(validate(JSON.parse(JSON.stringify(defaults))),defaults);
  assert.deepEqual(rgb("#ff0000"),[1,0,0]);
  assert.equal(validate({...defaults,contact:false,rate:0}).rate,0);
});
test("reject truncated, unbounded and unknown controls",()=>{
  for (const edit of [{version:2},{contact:1},{color:"red"},{rate:321},{seed:1.5},
    {start:undefined},{trail:Infinity},{lift:NaN},{mid:-1},{wind:.03},{mesh:"url"}])
    assert.throws(()=>validate({...defaults,...edit}));
  assert.throws(()=>validate(null));
});
