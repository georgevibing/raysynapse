import assert from "node:assert/strict";
import {execFileSync} from "node:child_process";
import {readFileSync} from "node:fs";
import {join, resolve} from "node:path";
import {pathToFileURL} from "node:url";
import {parseArgs} from "node:util";

const stride = 12;

// Read the actual CPU data delivered to WebGPU, without creating an adapter.
async function wasmMesh(dir) {
    const {default: create} = await import(pathToFileURL(join(dir,"last-coal.js")).href);
    const binary = readFileSync(join(dir,"last-coal.wasm"));
    const host = await create({locateFile: () => "data:application/wasm;base64," + binary.toString("base64")});
    host._prepare();
    try {
        const heap = host.HEAPU8.buffer;
        return {
            vertices: new Float32Array(heap, host._vertices(), host._vertexBytes()/4).slice(),
            indices: new Uint32Array(heap, host._indices(), host._indexBytes()/4).slice()
        };
    } finally {
        host._releaseMesh();
    }
}

function nativeMesh(exe) {
    const bytes = execFileSync(exe, [], {windowsHide:true, maxBuffer:128*1024*1024, timeout:60_000});
    const vertices = bytes.readUInt32LE(0), indices = bytes.readUInt32LE(4);
    assert.equal(bytes.length, 8 + vertices*stride*4 + indices*4, "Invalid native dump size");
    const buffer = bytes.buffer.slice(bytes.byteOffset+8, bytes.byteOffset+bytes.length);
    return {
        vertices: new Float32Array(buffer,0,vertices*stride),
        indices: new Uint32Array(buffer,vertices*stride*4,indices)
    };
}

function normalAngle(a,b,k) {
    const dot = a[k]*b[k] + a[k+1]*b[k+1] + a[k+2]*b[k+2];
    const length = Math.hypot(a[k],a[k+1],a[k+2])*Math.hypot(b[k],b[k+1],b[k+2]);
    assert(length>0, "Invalid normal");
    return Math.acos(Math.max(-1,Math.min(1,dot/length))) * 180/Math.PI;
}

export function compareMesh(native, web) {
    const a=native.vertices, b=web.vertices;
    assert.equal(a.length / stride, b.length / stride, "Vertex count differs");
    assert.equal(native.indices.length, web.indices.length, "Index count differs");
    assert(a.length && a.length % stride === 0, "Invalid vertex stride");
    assert(native.indices.length && native.indices.length % 3 === 0, "Invalid triangle count");
    const result = {
        vertices:a.length/stride, triangles:native.indices.length/3, indexMismatches:0,
        maxPositionMm:0, maxNormalDegrees:0, maxUV:0, maxColor:0,
        materialChanges:0, movedVertices:0, firstMoved:null
    };
    for(let i=0;i<native.indices.length;++i) {
        assert(native.indices[i]<result.vertices && web.indices[i]<result.vertices, "Out-of-range index");
        if(native.indices[i]!==web.indices[i]) ++result.indexMismatches;
    }
    for(let k=0;k<a.length;k+=stride) {
        for(let i=k;i<k+stride;++i)
            assert(Number.isFinite(a[i]) && Number.isFinite(b[i]), "Non-finite mesh data");
        const distance=1000*Math.hypot(a[k]-b[k],a[k+1]-b[k+1],a[k+2]-b[k+2]);
        result.maxPositionMm=Math.max(result.maxPositionMm,distance);
        result.maxNormalDegrees=Math.max(result.maxNormalDegrees,normalAngle(a,b,k+3));
        result.maxUV=Math.max(result.maxUV,Math.abs(a[k+6]-b[k+6]),Math.abs(a[k+7]-b[k+7]));
        for(let j=k+8;j<k+11;++j) result.maxColor=Math.max(result.maxColor,Math.abs(a[j]-b[j]));
        if(a[k+11]!==b[k+11]) ++result.materialChanges;
        if(distance>.1) {
            ++result.movedVertices;
            result.firstMoved??={id:k/stride,native:[...a.slice(k,k+3)],web:[...b.slice(k,k+3)]};
        }
    }
    result.pass=!result.movedVertices && !result.materialChanges && !result.indexMismatches &&
        result.maxNormalDegrees<=.5 && result.maxUV<=.0001 && result.maxColor<=.0001;
    return result;
}

if(import.meta.main) {
    const {values}=parseArgs({options:{native:{type:"string"},web:{type:"string"}}});
    assert(values.native,"Pass --native PATH_TO_MESH_DUMP and optionally --web WEB_PLAYER_DIRECTORY");
    const result=compareMesh(nativeMesh(resolve(values.native)),
        await wasmMesh(resolve(values.web??"out/coal-web/player")));
    console.log(JSON.stringify(result,null,2));
    if(!result.pass) process.exitCode=1;
}
