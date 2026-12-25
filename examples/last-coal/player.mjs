import {soundPlayer} from "./sound.mjs"
import create from "./last-coal.js"

const $ = (selector) => document.querySelector(selector)
const options = new URLSearchParams(location.search)
const canvas = $("canvas")
const report = $("output")
const reduced = matchMedia("(prefers-reduced-motion: reduce)").matches
let recording = false
let audio
let release = () => {}
const watch = () => {
    recording = true
    audio?.close()
    release()
    document.body.classList.add("recording")
    const video = $("video")
    video.hidden = false
    video.src = "https://raysynapse.com/media/last-coal.mp4"
    report.value = "Recorded on Windows · D3D12"
    video.play().catch(() => { report.value = "Use the video controls to play" })
}
$("#watch").onclick = $("#fallback").onclick = watch
const error = (e) => {
    audio?.close()
    $("#error").textContent = e.message || String(e)
    report.value = "Live view unavailable"
    console.error(e)
}
const clamp = (v, min, max) => Math.min(max, Math.max(min, v))
let shore = options.has("shore")
const live = new URL(location.href)
live.searchParams.delete("recording")
$("#live").href = live.href
const entrance = () => shore
    ? { orbit: .45, elevation: .12, radius: 2.16, x: 0, y: .025, z: 0 }
    : ({ orbit: 0.48, elevation: 0.255, radius: 1.47, x: 0, y: 0.415, z: 0 })
const kernels = ["advectMain", "divergenceMain", "pressureMain", "projectMain"]

// A freshly deployed shader can briefly miss at the edge. Retry once
// without the cached response. Compilation errors still surface immediately.
async function playerAsset(name) {
    const url = new URL(name, import.meta.url)
    try {
        const response = await fetch(url)
        if (response.ok || (response.status < 500 && ![404, 408].includes(response.status))) return response
    } catch (error) {
        if (!(error instanceof TypeError)) throw error
    }
    await new Promise(resolve => setTimeout(resolve, 350))
    return fetch(url, {cache: "reload"})
}

async function loadProgram(device, name) {
    const source = await playerAsset(name + ".wgsl")
    if (!source.ok) throw new Error("Missing shader " + name)
    const module = device.createShaderModule({ label: name, code: await source.text() })
    const info = await module.getCompilationInfo()
    for (const message of info.messages) {
        if (message.type === "error") throw new Error(name + " line " + message.lineNum + " " + message.message)
    }
    return { module, entryPoint: name }
}

async function loadMaterials(device) {
    const response = await playerAsset("coal.bin")
    if (!response.ok) throw new Error("Missing material texture coal.bin")
    const data = await response.arrayBuffer()
    const layers = 4, levels = 10, size = 512
    if (data.byteLength !== layers * 1398100) throw new Error("Expected 5592400 bytes in coal.bin")
    const texture = device.createTexture({
        label: "Coal materials", size: [size, size, layers], mipLevelCount: levels,
        format: "rgba8unorm", usage: GPUTextureUsage.TEXTURE_BINDING | GPUTextureUsage.COPY_DST
    })
    let offset = 0
    for (let layer = 0; layer < layers; layer++) {
        for (let mipLevel = 0; mipLevel < levels; mipLevel++) {
            const edge = size >> mipLevel
            device.queue.writeTexture({texture, mipLevel, origin: [0, 0, layer]},
                data, {offset, bytesPerRow: edge * 4}, [edge, edge, 1])
            offset += edge * edge * 4
        }
    }
    return texture.createView({dimension: "2d-array"})
}

async function setup() {
    const adapter = await navigator.gpu?.requestAdapter({ powerPreference: "high-performance" })
    if (!adapter) throw new Error("This scene needs hardware WebGPU. Try a current desktop browser with hardware acceleration enabled.")
    const timers = options.has("time") && adapter.features.has("timestamp-query")
    const device = await adapter.requestDevice({ requiredFeatures: timers ? ["timestamp-query"] : [] })
    let active = true
    release = () => { active = false; device.destroy() }
    if (recording) return release()
    device.lost.then(info => {
        if(info.reason==="destroyed")return
        active = false
        if(!recording) error(new Error("Graphics device lost. Reload to rebuild the scene."))
    })
    device.addEventListener("uncapturederror", (event) => {
        active = false
        if(!recording) error(event.error)
    })
    const [host, materials, programs] = await Promise.all([create(), loadMaterials(device), Promise.all(
        [...kernels, "meshVS", "meshPS", "screenVS", "compositePS", "particleStep", "moteVS", "motePS", "particleKeys", "particleHistogram", "particlePrefix", "particleScatter", "particleIndirect", "lightMain", "wetVS", "mirrorVS", "wetPS"].map(name => loadProgram(device, name))
    )])
    if (recording) return
    const capacity = Number(options.get("particles")??256)
    if(!Number.isInteger(capacity)||capacity<0||capacity>65536)throw Error("Choose 0 to 65536 particles")
    if(options.has("particles"))host._capacity(capacity)
    const ordered = !options.has("dense")
    const address = host._prepare()
    const plan = Array.from(new Uint32Array(host.HEAPU8.buffer, address, 11))
    const { width, height } = canvas
    const context = canvas.getContext("webgpu")
    const format = navigator.gpu.getPreferredCanvasFormat()
    context.configure({ device, format, alphaMode: "opaque", usage: GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.COPY_SRC })
    const buffer = (size, usage) => device.createBuffer({ size, usage })
    const upload = (offset, size, usage) => {
        const gpu = buffer(size, usage | GPUBufferUsage.COPY_DST)
        device.queue.writeBuffer(gpu, 0, host.HEAPU8, offset, size)
        return gpu
    }
    const vertices = upload(host._vertices(), host._vertexBytes(), GPUBufferUsage.VERTEX)
    const indices = upload(host._indices(), host._indexBytes(), GPUBufferUsage.INDEX)
    const count = indices.size / 4
    host._releaseMesh()
    const frame = buffer(320, GPUBufferUsage.UNIFORM | GPUBufferUsage.COPY_DST)
    const pair = stride => [0,1].map(() => buffer(64*128*64*stride, GPUBufferUsage.STORAGE))
    const velocity = pair(16), field = pair(16), pressure = pair(8)
    const computeLayout = device.createBindGroupLayout({
        entries: ["uniform", "read-only-storage", "read-only-storage", "storage", "storage", "read-only-storage", "storage"]
            .map((type, binding) => ({ binding, visibility: GPUShaderStage.COMPUTE, buffer: { type } }))
    })
    const groups = [0,1,2,3].map(key => {
        const i = key >> 1, p = key & 1
        const bindings = [frame, velocity[i], field[i], velocity[1-i], field[1-i], pressure[p], pressure[1-p]]
        return device.createBindGroup({layout: computeLayout,
            entries: bindings.map((buffer, binding) => ({ binding, resource: { buffer } }))
        })
    })
    const layout = device.createPipelineLayout({bindGroupLayouts:[computeLayout]})
    const compute = await Promise.all(kernels.map((label,i) =>
        device.createComputePipelineAsync({ label, layout, compute: programs[i] })))
    const blocks = Math.ceil(capacity/128)
    const motes = buffer(Math.max(1,capacity)*64, GPUBufferUsage.STORAGE)
    const keys = buffer(Math.max(1,2*capacity+16*blocks)*8, GPUBufferUsage.STORAGE)
    const args = buffer(16, GPUBufferUsage.STORAGE|GPUBufferUsage.INDIRECT)
    const digits = Array.from({length:8},(_,i)=>i?buffer(320,GPUBufferUsage.UNIFORM|GPUBufferUsage.COPY_DST):frame)
    const light = await device.createComputePipelineAsync({label:"Light regions",layout,compute:programs[16]})
    const particlesCompute = await Promise.all([8,11,12,13,14,15].map(i=>device.createComputePipelineAsync({
        label:programs[i].entryPoint,layout,compute:programs[i]
    })))
    const particleGroups = digits.map(constants=>device.createBindGroup({layout:computeLayout,
        entries:[constants,velocity[0],field[0],motes,keys,pressure[0],args]
            .map((buffer,binding)=>({binding,resource:{buffer}}))
    }))
    function stepParticles(pass,advance) {
        const dispatch=(index,digit,count)=>{
            pass.setPipeline(particlesCompute[index])
            pass.setBindGroup(0,particleGroups[digit])
            pass.dispatchWorkgroups(count)
        }
        if(blocks>0) {
            dispatch(advance?0:1,0,blocks)
            if(ordered)for(let digit=0;digit<8;digit++){
                dispatch(2,digit,blocks)
                dispatch(3,digit,1)
                dispatch(4,digit,blocks)
            }
        }
        if(ordered)dispatch(5,0,1)
    }
    const texture = (format, usage) => device.createTexture({
        size: [width,height], format, usage, sampleCount: 4
    }).createView()
    const scene = texture("rgba16float", GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING)
    const depth = texture("depth32float", GPUTextureUsage.RENDER_ATTACHMENT)
    const reflected = texture("rgba16float", GPUTextureUsage.RENDER_ATTACHMENT | GPUTextureUsage.TEXTURE_BINDING)
    const surface = (vertex,fragment) => device.createRenderPipelineAsync({
        label: "Opaque materials", layout: "auto",
        vertex: { ...programs[vertex], buffers: [{ arrayStride: 48, attributes: [
            {shaderLocation:0, format:"float32x3", offset:0},
            {shaderLocation:1, format:"float32x3", offset:12},
            {shaderLocation:2, format:"float32x2", offset:24},
            {shaderLocation:3, format:"float32x4", offset:32}
        ] }] },
        fragment: {...programs[fragment], targets:[{format:"rgba16float"}]},
        multisample: {count:4},
        depthStencil: {format:"depth32float",depthWriteEnabled:true,depthCompare:"less"}
    })
    const [mesh,wet,mirror] = await Promise.all([surface(4,5),surface(17,19),surface(18,19)])
    const composite = await device.createRenderPipelineAsync({
        label: "Luminous volume", layout:"auto",
        vertex:programs[6], fragment:{...programs[7],targets:[{format}]}
    })
    const over = {operation:"add",srcFactor:"one",dstFactor:"one-minus-src-alpha"}
    const particles = await device.createRenderPipelineAsync({
        label:"Sparks and ash",layout:"auto",vertex:programs[9],
        fragment:{...programs[10],targets:[{format,blend:{color:over,alpha:over}}]}
    })
    const particleDraw = device.createBindGroup({layout:particles.getBindGroupLayout(0), entries:[
        {binding:0,resource:{buffer:frame}}, {binding:7,resource:scene}, {binding:8,resource:{buffer:motes}}, {binding:9,resource:{buffer:keys}}
    ]})
    const inputs = [
        {binding:0,resource:{buffer:frame}}, {binding:10,resource:{buffer:velocity[1]}}
    ]
    const sampler = device.createSampler({
        addressModeU: "repeat", addressModeV: "repeat", addressModeW: "repeat",
        minFilter: "linear", magFilter: "linear", mipmapFilter: "linear"
    })
    const geometry = device.createBindGroup({layout:mesh.getBindGroupLayout(0),
        entries:[...inputs,{binding:1,resource:{buffer:velocity[0]}},{binding:2,resource:{buffer:field[0]}},
            {binding:11,resource:materials},{binding:12,resource:sampler}]})
    const wetBindings = pipeline => device.createBindGroup({layout:pipeline.getBindGroupLayout(0),
        entries:[...inputs,{binding:1,resource:{buffer:velocity[0]}},{binding:2,resource:{buffer:field[0]}},
            {binding:11,resource:materials},{binding:12,resource:sampler}]})
    const wetGroup=wetBindings(wet), mirrorGroup=wetBindings(mirror)
    const medium = device.createBindGroup({layout:composite.getBindGroupLayout(0),
        entries:[...inputs,{binding:2,resource:{buffer:field[0]}},{binding:1,resource:{buffer:velocity[0]}},{binding:7,resource:scene},{binding:13,resource:reflected}]})
    audio=soundPlayer(host,$("#sound"),playerAsset)
    window.inspectSound=audio.inspect
    let camera=entrance(), saved=null, paused=options.has("manual")||reduced, fuel=true
    let gust=0, tick=0, wind=0, mode=Number(options.get("mode")||0), exposure=1, highOrder=true
    let water=options.has("water"), hearth=options.has("hearth"), scatter=options.has("scatter"), refraction=options.has("refraction")
    function syncOptics(){
        host._optics(scatter,refraction,hearth,water)
        $("#water").setAttribute("aria-pressed",String(water&&mode===0))
        $("#hearth").setAttribute("aria-pressed",String(hearth&&mode===0))
        $("#scatter").setAttribute("aria-pressed",String(scatter&&mode===0))
        $("#refraction").setAttribute("aria-pressed",String(refraction&&mode===0))
    }
    $("#water").onclick=()=>{water=!water;syncOptics()}
    $("#hearth").onclick=()=>{hearth=!hearth;syncOptics()}
    $("#scatter").onclick=()=>{scatter=!scatter;syncOptics()}
    $("#refraction").onclick=()=>{refraction=!refraction;syncOptics()}
    syncOptics()
    const held=new Set()
    const queries = timers ? device.createQuerySet({type:"timestamp",count:4}) : null
    const timings = timers ? buffer(256*512,GPUBufferUsage.QUERY_RESOLVE|GPUBufferUsage.COPY_SRC) : null
    const submitTimes=[]
    let timed=0, owed=0
    const stamp = (start,end) => queries && timed<512
        ? { querySet:queries,beginningOfPassWriteIndex:start,endOfPassWriteIndex:end } : undefined
    function draw(advance=true, show=true, take=0) {
        if (!active) return
        const start=performance.now()
        const {orbit,elevation,radius,x,y,z}=camera
        const w=wind+(gust ? 1.55*Math.sin(Math.PI*(48-gust)/48) : 0)
        const offset=take?host._take(width,height,take,options.has("film")):host._tick(width,height,advance,orbit,elevation,radius,x,y,z,w,fuel,mode,exposure,highOrder)
        if(take) {
            const values=new Float32Array(host.HEAPU8.buffer,offset,80)
            const radius=values[43]
            const x=values[40]+radius*values[52],y=values[41]+radius*values[53],z=values[42]+radius*values[54]
            camera={x,y,z,radius,orbit:Math.atan2(-values[52],-values[54]),elevation:Math.asin(-values[53])}
            fuel=values[9]>0
        }
        device.queue.writeBuffer(frame,0,host.HEAPU8,offset,320)
        if(ordered) {
            const snapshot=new Float32Array(host.HEAPU8.buffer,offset,80).slice()
            for(let i=1;i<8;i++){
                snapshot[76]=i
                device.queue.writeBuffer(digits[i],0,snapshot)
            }
        }
        const encoder=device.createCommandEncoder()
        const refreshLight=hearth&&scatter&&mode===0
        if (advance||ordered||refreshLight) {
            if(advance){tick++; gust=Math.max(0,gust-1)}
            const solve=encoder.beginComputePass({timestampWrites:stamp(0,1)})
            if(advance&&mode!==4)for(const pass of plan) {
                solve.setPipeline(compute[pass>>2])
                solve.setBindGroup(0,groups[pass&3])
                solve.dispatchWorkgroups(8,32,16)
            }
            if((advance||refreshLight)&&mode!==4) {
                solve.setPipeline(light)
                solve.setBindGroup(0,groups[0])
                solve.dispatchWorkgroups(host._lightGroups())
            }
            if(mode!==4)stepParticles(solve,advance)
            solve.end()
        }
        if (show) {
            const surfacePass=(target,pipeline,bindings)=>{
                const opaque=encoder.beginRenderPass({
                    colorAttachments:[{view:target,loadOp:"clear",storeOp:"store",clearValue:[0,0,0,0]}],
                    depthStencilAttachment:{view:depth,depthLoadOp:"clear",depthClearValue:1,depthStoreOp:"discard"},
                    timestampWrites:queries&&timed<512&&pipeline!==wet?{querySet:queries,beginningOfPassWriteIndex:2}:undefined
                })
                opaque.setPipeline(pipeline)
                opaque.setBindGroup(0,bindings)
                opaque.setVertexBuffer(0,vertices)
                opaque.setIndexBuffer(indices,"uint32")
                opaque.drawIndexed(pipeline===mesh?count:count-6)
                opaque.end()
            }
            if(water&&mode===0){
                surfacePass(reflected,mirror,mirrorGroup)
                surfacePass(scene,wet,wetGroup)
            }else surfacePass(scene,mesh,geometry)
            const display=encoder.beginRenderPass({
                colorAttachments:[{view:context.getCurrentTexture().createView(),loadOp:"clear",storeOp:"store",clearValue:[0,0,0,1]}],
                timestampWrites:queries&&timed<512?{querySet:queries,endOfPassWriteIndex:3}:undefined
            })
            display.setPipeline(composite)
            display.setBindGroup(0,medium)
            display.draw(3)
            if(mode!==4) {
                display.setPipeline(particles)
                display.setBindGroup(0,particleDraw)
                if(ordered)display.drawIndirect(args,0)
                else if(capacity)display.draw(6,capacity)
            }
            display.end()
            if(timers&&advance&&timed<512) encoder.resolveQuerySet(queries,0,4,timings,256*timed++)
        }
        device.queue.submit([encoder.finish()])
        if(timers&&show&&advance&&submitTimes.length<512)submitTimes.push(performance.now()-start)
    }
    async function readTimings() {
        if (!timers) return null
        const submitted=submitTimes.slice(0,timed)
        const staging=buffer(timings.size,GPUBufferUsage.MAP_READ|GPUBufferUsage.COPY_DST)
        const copy=device.createCommandEncoder()
        copy.copyBufferToBuffer(timings,0,staging,0,staging.size)
        device.queue.submit([copy.finish()])
        await staging.mapAsync(GPUMapMode.READ)
        const data=new BigUint64Array(staging.getMappedRange())
        const rows=Array.from({length:submitted.length},(_,i)=>{
            const [a,b,c,d]=data.subarray(i*32,i*32+4)
            return [Number(b-a)/1e6,Number(d-c)/1e6,Number(d-a)/1e6,submitted[i]]
        })
        staging.unmap()
        staging.destroy()
        return rows
    }
    const update=()=>{
        if(recording)return
        audio.pause(paused)
        report.value="WebGPU · "+(paused?"Paused":"Live")+" · "+(tick/60).toFixed(1)+" s"
        $("#speed").textContent=wind.toFixed(2)+" m/s"
        $("#pause").textContent=paused?"Play":"Pause"
        $("#fuel").textContent=fuel?"Cut fuel":"Relight"
    }
    const reset=()=>{
        host._restart()
        timed=submitTimes.length=owed=tick=gust=wind=0
        held.clear()
        fuel=true
        $("input").value="0"
        camera=entrance()
        saved=null
        draw()
        audio.restart()
        update()
    }
    $("#quality").onchange=e=>{highOrder=e.target.value==="high"; reset()}
    $("#reset").onclick=reset
    const viewLabel=()=>{ $("#view").textContent=shore ? "Frame the fire · C" : "Frame the water · C" }
    viewLabel()
    $("#view").onclick=()=>{
        shore=!shore
        saved=null
        camera=entrance()
        viewLabel()
        $("details").open=false
        canvas.focus({preventScroll:true})
    }
    $("#step").onclick=()=>{paused=true;draw();update()}
    $("#pause").onclick=()=>{paused=!paused; update()}
    $("#fuel").onclick=()=>{fuel=!fuel; update()}
    $("#gust").onclick=()=>{gust=48; paused=false; update()}
    $("input").oninput=e=>{wind=Number(e.target.value);update()}
    canvas.onpointerdown=e=>canvas.setPointerCapture(e.pointerId)
    canvas.onpointermove=e=>{
        if (!canvas.hasPointerCapture(e.pointerId) && !saved) return
        camera.orbit-=e.movementX*.004
        camera.elevation=clamp(camera.elevation+e.movementY*.004,-1.52,1.52)
    }
    canvas.onwheel=e=>{
        e.preventDefault()
        if(saved)return
        camera.radius=clamp(camera.radius*Math.exp(e.deltaY*.001),.12,3.8)
        if(shore) {
            const u=clamp((camera.radius-.85)/(2.16-.85),0,1)
            camera.y=.377-.352*u*u*(3-2*u)
        }
    }
    window.addEventListener("keydown",e=>{
        if(recording||e.altKey||e.ctrlKey||e.metaKey) return
        if(e.code==="KeyM"&&!e.repeat)$("#sound").click()
        if(e.target.matches("input,select")) return
        if(e.code==="Space"&&e.target.matches("summary,button,a"))return
        held.add(e.code)
        if(e.repeat) return
        if(e.code==="Backquote"){
            if(saved){camera=saved; saved=null}
            else {
                saved={...camera}
                camera.x+=Math.sin(camera.orbit)*Math.cos(camera.elevation)*camera.radius
                camera.z+=Math.cos(camera.orbit)*Math.cos(camera.elevation)*camera.radius
                camera.y+=Math.sin(camera.elevation)*camera.radius
                camera.radius=0
            }
        }
        if(e.code==="KeyH")document.body.classList.toggle("clean")
        if(e.code==="KeyC")$("#view").click()
        if(e.code==="KeyP")$("#water").click()
        if(e.code==="KeyB")$("#hearth").click()
        if(e.code==="KeyL")$("#scatter").click()
        if(e.code==="KeyT")$("#refraction").click()
        if(e.code==="Space"){e.preventDefault();$("#pause").click()}
        if(e.code==="Period"){paused=true;draw();update()}
        if(e.code==="KeyR")reset()
    })
    window.addEventListener("keyup",e=>held.delete(e.code))
    window.addEventListener("blur",()=>held.clear())
    function move(dt){
        if(!saved)return
        const axis=(a,b)=>(Number(held.has("Key"+a))-Number(held.has("Key"+b)))*dt*.55
        const f=axis("W","S"), r=axis("D","A")
        camera.x+=Math.cos(camera.orbit)*r-Math.sin(camera.orbit)*f
        camera.z-=Math.sin(camera.orbit)*r+Math.cos(camera.orbit)*f
        camera.y+=axis("E","Q")
    }
    if(options.has("clean")) document.body.classList.add("clean")
    if(options.has("manual")){
        window.coal={
            draw, readTimings, reset,
            info:()=>({tick,width,height,vertices:vertices.size/48,triangles:count/3,
                adapter:adapter.info?.description, vendor:adapter.info?.vendor, architecture:adapter.info?.architecture,
                fallback:adapter.info?.isFallbackAdapter, capacity, ordered, mode, samples:4, highOrder,
                water:water&&mode===0,hearth:hearth&&mode===0,scatter:scatter&&mode===0,refraction:refraction&&mode===0,camera:{...camera},exposure,fuel, timers, active}),
            set:values=>{
                camera={...camera,...values.camera}
                fuel=values.fuel??fuel
                wind=values.wind??wind
                mode=values.mode??mode
                exposure=values.exposure??exposure
                highOrder=values.highOrder??highOrder
                if("water" in values||"hearth" in values||"scatter" in values||"refraction" in values||"mode" in values){
                    water=values.water??water
                    hearth=values.hearth??hearth
                    scatter=values.scatter??scatter
                    refraction=values.refraction??refraction
                    syncOptics()
                }
            },
            wait:()=>device.queue.onSubmittedWorkDone()
        }
        update()
        return
    }
    let previous=performance.now(), rateStart=previous, presentations=0
    function animate(now){
        if(!active||recording)return
        const dt=clamp((now-previous)/1000,0,.05)
        previous=now
        presentations++
        if(now-rateStart>=1000) {
            const fps=Math.round(1000*presentations/(now-rateStart))
            $("#rate").textContent="1672 × 941 · 4× MSAA · "+fps+" redraws/s"
            rateStart=now
            presentations=0
        }
        move(dt)
        if(!paused) owed+=dt*60
        const steps=Math.floor(owed)
        owed-=steps
        for(let i=1;i<steps;i++)draw(true,false)
        draw(steps>0)
        audio.update(dt)
        if(tick%6===0)update()
        requestAnimationFrame(animate)
    }
    if(recording)return
    reset()
    if(reduced) {
        for(let i=1;i<100;i++)draw(true,i===99)
        update()
    }
    requestAnimationFrame(animate)
}
if(options.has("recording"))watch()
else setup().catch(e=>{release();if(!recording)error(e)})
