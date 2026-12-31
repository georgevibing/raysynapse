// SPDX-License-Identifier: MIT
// Portable vendor transport ownership, selection, shader register and D3D12
// integration contracts. Compiles and runs portable C++23 code without vendor
// binaries or a Windows GPU.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import test from 'node:test';

const root = resolve(import.meta.dirname, '..');
const windows = process.platform === 'win32';
const compiler = process.env.CXX || (windows ? 'cl.exe' : 'c++');

function compileAndRun(name, sources, defines = [], includeDirs = []) {
  const output = join(root, 'out/upscaling-vendors', name);
  mkdirSync(output, { recursive: true });
  const binary = join(output, windows ? `${name}.exe` : name);
  const args = windows
    ? [
        '/nologo', '/std:c++latest', '/EHsc', '/W4', '/WX', '/permissive-', '/utf-8',
        ...includeDirs.map(dir => `/I${dir}`),
        ...defines.map(def => `/D${def}`),
        ...sources, `/Fe:${binary}`,
      ]
    : [
        '-std=c++23', '-O1', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
        ...includeDirs.flatMap(dir => ['-I', dir]),
        ...defines.map(def => `-D${def}`),
        ...sources, '-o', binary,
      ];
  const build = spawnSync(compiler, args, { cwd: output, encoding: 'utf8', timeout: 150000, maxBuffer: 8 * 1024 * 1024 });
  assert.ifError(build.error);
  assert.equal(build.status, 0, build.stdout + build.stderr);
  const run = spawnSync(binary, [], { cwd: root, encoding: 'utf8', timeout: 20000, maxBuffer: 1024 * 1024 });
  assert.ifError(run.error);
  assert.equal(run.status, 0, run.stdout + run.stderr);
  return run.stdout;
}

function findSlangc() {
  const tools = join(root, 'out/tools');
  if (existsSync(tools)) {
    const folders = readdirSync(tools).filter(entry => entry.startsWith('slang-')).sort().reverse();
    for (const folder of folders) {
      const candidate = join(tools, folder, 'bin', windows ? 'slangc.exe' : 'slangc');
      if (existsSync(candidate)) return candidate;
    }
  }
  const probe = spawnSync(windows ? 'slangc.exe' : 'slangc', ['-v'], { encoding: 'utf8', timeout: 5000 });
  return probe.error ? null : (windows ? 'slangc.exe' : 'slangc');
}

test('portable vendor selection order and every UpscaleReason pass strict C++23 compilation', { timeout: 180000 }, () => {
  const dir = join(root, 'engine/device/upscaling');
  const out = compileAndRun('vendor-plan', [join(dir, 'vendor-plan-tests.cpp'), join(dir, 'plan.cpp')]);
  assert.match(out, /vendor selection: all contracts passed/);
});

test('TransportOwner validates settings, enforces startup/shutdown order and handles AMD-only without proxy attach', { timeout: 180000 }, () => {
  const upscaleDir = join(root, 'engine/device/d3d12/upscale');
  const harnessDir = join(root, 'out/upscaling-vendors/transport-owner-src');
  mkdirSync(harnessDir, { recursive: true });
  const harness = join(harnessDir, 'transport-owner-test.cpp');
  writeFileSync(harness, `// Generated portable test for TransportOwner.
#include "engine/device/d3d12/upscale/transport-owner.hpp"
#include "engine/device/device.hpp"
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

struct ID3D12Device {};
struct IDXGISwapChain3 {};

namespace {
using namespace engine::gpu;
using namespace engine::gpu::d3d12::upscale::vendor;

void require(bool ok, const char* msg) { if (!ok) throw std::runtime_error(msg); }

void expectInvalid(const VendorUpscaling& cfg, std::string_view field) {
    bool threw = false;
    try { TransportOwner::validate(cfg); }
    catch (const std::invalid_argument& e) {
        threw = true;
        require(std::string_view(e.what()).find(field) != std::string_view::npos, "invalid_argument must name field");
    }
    require(threw, "expected invalid_argument");
}

void testValidation() {
    const auto abs = std::filesystem::temp_directory_path();
    TransportOwner::validate({});
    TransportOwner::validate({.projectId = "7ba1e635-941b-4ff0-b84e-cf64b36bd29e", .engineVersion = "1.0", .nvidiaRuntime = abs / "nv", .amdRuntime = abs / "amd"});
    TransportOwner::validate({.applicationId = 42, .nvidiaRuntime = abs / "nv"});
    TransportOwner::validate({.amdRuntime = abs / "amd"});
    expectInvalid({.nvidiaRuntime = "relative/nv"}, "nvidiaRuntime");
    expectInvalid({.amdRuntime = "relative/amd"}, "amdRuntime");
    expectInvalid({.applicationId = 1, .nvidiaRuntime = abs / ".." / "nv"}, "nvidiaRuntime");
    expectInvalid({.amdRuntime = abs / ".." / "amd"}, "amdRuntime");
    expectInvalid({.amdRuntime = abs / "bad*name"}, "amdRuntime");
    expectInvalid({.projectId = "00000000-0000-0000-0000-000000000000", .engineVersion = "1.0", .nvidiaRuntime = abs / "nv"}, "projectId");
    expectInvalid({.projectId = "not-a-uuid"}, "projectId");
    expectInvalid({.projectId = "7ba1e635-941b-4ff0-b84e-cf64b36bd29e", .engineVersion = "", .nvidiaRuntime = abs / "nv"}, "engineVersion");
    std::string nulVersion = "1.0"; nulVersion.push_back('\\0'); nulVersion += "x";
    expectInvalid({.engineVersion = nulVersion}, "engineVersion");
}

#ifndef ENGINE_UPSCALE_TESTING
void testProductionStubs() {
    const auto abs = std::filesystem::temp_directory_path();
    VendorUpscaling cfg{.projectId = "7ba1e635-941b-4ff0-b84e-cf64b36bd29e", .engineVersion = "1.0",
                        .nvidiaRuntime = abs / "nv", .amdRuntime = abs / "amd"};
    TransportOwner owner(cfg, false);
    ID3D12Device device{};
    IDXGISwapChain3 chain{};
    IDXGISwapChain3* chainPtr = &chain;
    owner.bind(device);
    owner.attach(chainPtr);
    require(chainPtr == &chain, "stub build must not touch swap chain");
    require(owner.dlss() == nullptr && owner.amd() == nullptr, "stub build must not expose live adapters");
    require(owner.query(true, {1920, 1080}).reason == Reason::notBuilt, "stub DLSS must report notBuilt");
    require(owner.query(false, {1920, 1080}).reason == Reason::notBuilt, "stub AMD must report notBuilt");
    require(owner.bytes(true) == 0 && owner.bytes(false) == 0, "stub bytes must be zero");
    require(owner.requested(true) && owner.requested(false), "requested flags must reflect paths");
    owner.stop(); owner.stop();
}
#else
struct Log {
    std::vector<std::string> events;
    unsigned queries = 0;
    bool failShutdown = false;
    void add(std::string s) { events.push_back(std::move(s)); }
    std::size_t index(std::string_view name) const {
        for (std::size_t i = 0; i < events.size(); ++i) if (events[i] == name) return i;
        return events.size();
    }
    std::size_t count(std::string_view name) const {
        std::size_t n = 0; for (const auto& e : events) n += e == name; return n;
    }
};
struct StubAdapter final : Adapter {
    Log& log;
    bool nvidia;
    bool stopped = false;
    Reason why = Reason::none;
    StubAdapter(Log& l, bool nv) : log(l), nvidia(nv) { log.add(nv ? "create-nv" : "create-amd"); }
    ~StubAdapter() override { log.add(nvidia ? "dtor-nv" : "dtor-amd"); }
    Support query(Size output) override {
        ++log.queries;
        Support s;
        s.provider = nvidia ? UpscaleActive::dlss : UpscaleActive::off;
        s.available = true;
        s.reason = nvidia ? Reason::none : Reason::providerSelected;
        for (auto& m : s.modes) { m.available = true; m.reason = Reason::none; m.width = output.width; m.height = output.height; m.estimatedBytes = 4096; }
        return s;
    }
    bool prepare(View, const Settings&) override { return true; }
    bool encode(View, ID3D12GraphicsCommandList&, const Frame&) override { return true; }
    void submitted(View) override {}
    void discarded(View) override {}
    void reset(View) override {}
    void release(View) override {}
    Selection selected(View) const override { return {}; }
    std::uint64_t bytes() const override { return stopped ? 0 : (nvidia ? 65536 : 32768); }
    Reason reason() const override { return why; }
    std::string_view detail() const override { return ""; }
    void shutdown() override {
        require(!stopped, "adapter shutdown called twice");
        stopped = true;
        if (log.failShutdown) why = Reason::evaluationFailed;
        log.add(nvidia ? "shutdown-nv" : "shutdown-amd");
    }
};
std::unique_ptr<Adapter> mk(void* u, bool nv) { return std::make_unique<StubAdapter>(*static_cast<Log*>(u), nv); }
bool bindFn(void* u, Adapter&, ID3D12Device&) { static_cast<Log*>(u)->add("bind"); return true; }
bool attachFn(void* u, Adapter&, IDXGISwapChain3*& c) { require(c != nullptr, "null chain"); static_cast<Log*>(u)->add("attach"); return true; }
void eventFn(void* u, TestEvent e) {
    static constexpr const char* names[]{"beforeGraphics", "deviceReady", "chainAttached", "presented", "shutdown", "destroyed"};
    static_cast<Log*>(u)->add(names[static_cast<unsigned>(e)]);
}

void testLifecycle() {
    const auto abs = std::filesystem::temp_directory_path();
    ID3D12Device device{};
    IDXGISwapChain3 chain{};
    {
        Log log;
        TestFactory factory{&log, mk, bindFn, attachFn, eventFn};
        installTestFactory(&factory);
        {
            VendorUpscaling cfg{.projectId = "7ba1e635-941b-4ff0-b84e-cf64b36bd29e", .engineVersion = "1.0",
                                .nvidiaRuntime = abs / "nv", .amdRuntime = abs / "amd"};
            TransportOwner owner(cfg, false);
            require(owner.dlss() == nullptr && owner.amd() == nullptr, "no live adapters before bind/attach");
            owner.bind(device);
            require(owner.amd() != nullptr && owner.dlss() == nullptr, "DLSS waits for swap chain attach");
            require(owner.query(true, {1920, 1080}).reason == Reason::noPresentChain, "unattached DLSS must report noPresentChain");
            IDXGISwapChain3* ptr = &chain;
            owner.attach(ptr);
            require(owner.dlss() != nullptr, "attached DLSS must be live");
            require(owner.query(true, {1920, 1080}).available, "attached DLSS query must succeed");
            const auto qBefore = log.queries;
            (void)owner.query(true, {1920, 1080});
            require(log.queries == qBefore, "identical output size query must be cached");
            (void)owner.query(true, {1280, 720});
            require(log.queries == qBefore + 1, "changed output size must re-query");
            require(owner.presentedFrame() == 1, "presentedFrame must start at 1");
            owner.presented();
            require(owner.presentedFrame() == 2, "presentedFrame must advance");
            require(owner.bytes(true) == 65536 && owner.bytes(false) == 32768, "reported adapter bytes");
            owner.memoryLimit(128ULL * 1024 * 1024);
            owner.constrainMemoryLimit(64ULL * 1024 * 1024);
            owner.refused(true, Reason::evaluationFailed, "synthetic encode failure");
            require(owner.dlss() == nullptr && owner.refusal(true) != nullptr && owner.refusal(true)->reason == Reason::evaluationFailed,
                    "refused DLSS must latch");
            require(owner.amd() != nullptr && owner.refusal(false) == nullptr, "DLSS refusal must not clobber AMD");
            owner.stop(); owner.stop();
            require(owner.dlss() == nullptr && owner.amd() == nullptr, "stop clears live adapters");
        }
        installTestFactory(nullptr);
        require(log.index("beforeGraphics") < log.index("create-nv"), "DLSS creates after beforeGraphics");
        require(log.index("create-nv") < log.index("deviceReady"), "DLSS creates before deviceReady");
        require(log.index("deviceReady") < log.index("create-amd"), "AMD creates after deviceReady");
        require(log.index("attach") < log.index("chainAttached") && log.index("chainAttached") < log.index("presented"), "attach precedes Present");
        require(log.index("shutdown-nv") < log.index("destroyed") && log.index("destroyed") < log.index("dtor-nv"), "shutdown precedes destruction");
        require(log.count("shutdown") == 1 && log.count("destroyed") == 1, "shutdown and destroyed happen once");
    }
    // AMD-only session: zero attach, zero DLSS creation.
    {
        Log log;
        TestFactory factory{&log, mk, bindFn, attachFn, eventFn};
        installTestFactory(&factory);
        {
            TransportOwner owner({.amdRuntime = abs / "amd"}, false);
            owner.bind(device);
            IDXGISwapChain3* ptr = &chain;
            owner.attach(ptr);
            require(owner.dlss() == nullptr && owner.amd() != nullptr, "AMD-only must expose AMD only");
            require(owner.query(true, {1920, 1080}).reason == Reason::notPrepared, "empty nvidiaRuntime reports notPrepared");
            require(owner.query(false, {1920, 1080}).available, "AMD-only query succeeds");
            owner.presented();
            owner.stop();
        }
        installTestFactory(nullptr);
        require(log.count("create-nv") == 0 && log.count("attach") == 0 && log.count("chainAttached") == 0,
                "AMD-only session must never create DLSS or attach proxy");
        require(log.index("beforeGraphics") < log.index("deviceReady") && log.index("deviceReady") < log.index("create-amd"),
                "AMD-only startup binds after device creation");
    }
}
#endif
} // namespace

int main() {
    try {
        testValidation();
#ifndef ENGINE_UPSCALE_TESTING
        testProductionStubs();
        std::cout << "TransportOwner production tests passed\\n";
#else
        testLifecycle();
        std::cout << "TransportOwner lifecycle tests passed\\n";
#endif
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\\n';
        return 1;
    }
}
`);
  const sources = [
    harness,
    join(upscaleDir, 'transport-owner.cpp'),
    join(upscaleDir, 'dlss.cpp'),
    join(upscaleDir, 'amd.cpp'),
    join(upscaleDir, 'runtime.cpp'),
    join(upscaleDir, 'runtime-json.cpp'),
  ];
  const includes = [root];
  for (const candidate of ['out/deps/glm', 'out/core/_deps/glm-src', 'out/kit-check/_deps/glm-src', 'out/stage/_deps/glm-src', 'out/physics/_deps/glm-src']) {
    const dir = join(root, candidate);
    if (existsSync(join(dir, 'glm/glm.hpp'))) { includes.push(dir); break; }
  }
  const prod = compileAndRun('transport-owner-prod', sources, [], includes);
  assert.match(prod, /TransportOwner production tests passed/);
  const testing = compileAndRun('transport-owner-testing', sources, ['ENGINE_UPSCALE_TESTING=1'], includes);
  assert.match(testing, /TransportOwner lifecycle tests passed/);
});

test('upscale-vendor.slang compiles cleanly for SM 6.5 and matches vendor-part root registers', { timeout: 60000 }, (t) => {
  const shader = join(root, 'engine/device/shaders/upscaling/upscale-vendor.slang');
  const part = readFileSync(join(root, 'engine/device/d3d12/upscale/vendor-part.cpp'), 'utf8');
  const slangSource = readFileSync(shader, 'utf8');
  // Pure source and root-register contracts always run, even without slangc.
  assert.match(slangSource, /parameters\.jitter/);
  assert.match(slangSource, /clamp\(z,\s*0\.,\s*65504\.\)/);
  assert.match(part, /static_assert\(sizeof\(Constants\) == 48/);
  assert.match(part, /depthInput\{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,\s*1,\s*0,\s*0,\s*0\}/);
  assert.match(part, /maskInput\{D3D12_DESCRIPTOR_RANGE_TYPE_SRV,\s*1,\s*1,\s*0,\s*0\}/);
  assert.match(part, /maskOutputs\{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,\s*2,\s*0,\s*0,\s*0\}/);
  assert.match(part, /exposureOutput\{D3D12_DESCRIPTOR_RANGE_TYPE_UAV,\s*1,\s*2,\s*0,\s*0\}/);

  const slangc = findSlangc();
  if (!slangc) {
    if (process.env.RAYSYNAPSE_REQUIRE_SLANG === '1') {
      assert.fail('RAYSYNAPSE_REQUIRE_SLANG=1 but slangc was not found in out/tools or PATH');
    }
    t.diagnostic('slangc not present in out/tools or PATH; ran source/register checks only (set RAYSYNAPSE_REQUIRE_SLANG=1 to require SM 6.5 compile)');
    return;
  }
  const entries = [
    ['masks', 'compute', ['register(b0)', 'register(t1)', 'register(u0)', 'register(u1)']],
    ['exposure', 'compute', ['register(u2)']],
    ['physicalDepth', 'fragment', ['register(b0)', 'register(t0)']],
  ];
  for (const [entry, kind, registers] of entries) {
    const out = spawnSync(slangc, [shader, '-target', 'hlsl', '-profile', 'sm_6_5', '-stage', kind, '-entry', entry],
      { encoding: 'utf8', timeout: 20000, maxBuffer: 4 * 1024 * 1024 });
    assert.ifError(out.error);
    assert.equal(out.status, 0, `${entry}: ${out.stderr}`);
    assert.equal(out.stderr.trim(), '', `${entry} emitted warnings: ${out.stderr}`);
    for (const reg of registers) assert(out.stdout.includes(reg), `${entry} missing ${reg}`);
  }
});

test('D3D12 vendor transport, shutdown order, refusal harness and workflow stay consistent', () => {
  const partHeader = readFileSync(join(root, 'engine/device/d3d12/upscale-part.hpp'), 'utf8');
  const vendorPart = readFileSync(join(root, 'engine/device/d3d12/upscale/vendor-part.cpp'), 'utf8');
  const steps = readFileSync(join(root, 'engine/device/d3d12/upscale/steps.hpp'), 'utf8');
  const viewPart = readFileSync(join(root, 'engine/device/passes/upscale-view.hpp'), 'utf8');
  const transport = readFileSync(join(root, 'engine/device/d3d12/transport.cpp'), 'utf8');
  const contextHeader = readFileSync(join(root, 'engine/device/d3d12/context.hpp'), 'utf8');
  const contextSource = readFileSync(join(root, 'engine/device/d3d12/context.cpp'), 'utf8');
  const displaySource = readFileSync(join(root, 'engine/device/d3d12/display.cpp'), 'utf8');
  const refusals = readFileSync(join(root, 'examples/kit-check/vendor-refusals.cpp'), 'utf8');
  const workflow = readFileSync(join(root, '.github/workflows/upscaling.yml'), 'utf8');

  // Every pure virtual on UpscalePart is overridden in vendor-part.cpp, and no
  // inline default body leaves a named unused parameter (MSVC C4100).
  const pureVirtuals = [...partHeader.matchAll(/virtual\s+[^;()]+?\b(\w+)\s*\([^)]*\)[^;]*=\s*0\s*;/g)].map(m => m[1]);
  assert(pureVirtuals.length >= 11 && pureVirtuals.includes('steps'), 'expected the full UpscalePart interface');
  for (const method of pureVirtuals) {
    assert.match(vendorPart, new RegExp(`\\b${method}\\s*\\([^)]*\\)[^;{]*\\boverride\\b`),
      `vendor-part.cpp must override UpscalePart::${method}`);
  }
  assert.match(partHeader, /prepareVendor\([^)]*bool\s*=\s*false\)\s*\{\}/);
  assert.match(vendorPart, /prepareVendor\([^)]*bool compositeSnapshot = false\) override/);
  assert.match(vendorPart, /prepare\([^)]*bool compositeSnapshot = false\) override/);
  assert.match(vendorPart, /evaluateVendor\([^)]*List\* transfer = nullptr\) override/);
  assert.match(vendorPart, /encode\([^)]*const EffectContext::Source& exposure\) override/);
  assert.match(vendorPart, /spatial\([^)]*const EffectContext::Source& exposure\) override/);

  // Exposure t4 binding, AMD-only reflection/composite snapshot & R8 split,
  // non-stalling exposure init, post-encode submission, and UINT root counts.
  assert.match(viewPart, /case Resource::exposure: return at\.lent\(one, exposure, use\);/);
  assert.match(steps, /default: return \{from, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COMMON\};/);
  assert.match(viewPart, /if \(linear && exposure == Source\{\}\)\s*throw/);
  assert.match(vendorPart, /names\{"Vendor composed color", "Vendor composite snapshot", "Vendor RGB and physical depth", "Vendor packed masks"\};\s*const auto wanted = passes::upscale::wanted\(pictures\.render, pictures\.output, wantSnapshot\);\s*passes::upscale::each\(wantSnapshot,[^;]*\{\s*texture\(pictures\[which\]\.resource, EffectContext::described\(\*one\+\+\), readable, names\[unsigned\(which\)\]\);/);
  assert.match(vendorPart, /if \(amd\) \{[^}]*stored\(next->reactive, pictures\.render, DXGI_FORMAT_R8_UNORM[^}]*stored\(next->composition, pictures\.render, DXGI_FORMAT_R8_UNORM[^}]*\} else[^;]*stored\(next->biasHint, pictures\.render, DXGI_FORMAT_R8_UNORM/);
  // The steps are those of the vendor only while it draws. NVIDIA's mask is a hint, so it keeps no picture and marks no clouds.
  assert.match(vendorPart, /UpscaleSteps& steps\(\) override \{ return vendorActive\(\) \? \*around : portable->steps\(\); \}/);
  assert.match(vendorPart, /around->use\(inputs, &pictures, nvidia\);/);
  assert.match(viewPart, /bool take\(const CloudInputs& of\) \{ return view\.take\(hinted \? CloudInputs\{\} : of, compares\(\)\); \}/);
  assert.match(viewPart, /void reflections\([^)]*\) \{\s*if \(compares\(\)\)/);
  assert.doesNotMatch(vendorPart, /context\.wait\(initFlight\.serial\)/,
    'prepareVendor must rely on direct-queue ordering and wait only on failure');
  assert.match(vendorPart, /pending\.serial = initFlight\.serial;/);
  assert.doesNotMatch(vendorPart, /Root32BitConstants\([^,]+,\s*sizeof\(/,
    'root 32-bit constant counts must cast sizeof(...)/4 to UINT for MSVC /W4');
  const encodeAt = vendorPart.indexOf('adapter->encode(view');
  const submitSceneAt = vendorPart.indexOf('context.submit(scene)');
  const submitVendorAt = vendorPart.indexOf('context.submit(*flight.list.Get())');
  const resetAt = vendorPart.indexOf('scene.Reset(&sceneAllocator');
  assert(encodeAt > 0 && encodeAt < submitSceneAt && submitSceneAt < submitVendorAt && submitVendorAt < resetAt,
    'vendor-part.cpp must encode before submitting scene, then vendor list, then resetting display list');
  assert.match(vendorPart, /transition\(\*flight\.list\.Get\(\),\s*\*result\.Get\(\),\s*writable,\s*readable\)/);
  assert.match(vendorPart, /if \(releasing && context\.finished\(releaseSerial\)\)/);

  // Transport error latch, per-provider refusal, unified reflection+foreground prep, no removed flags.
  assert.doesNotMatch(transport, /\bupscaleUnsupported\b|\blateStock\b/);
  assert.match(transport, /\.vendorUpscaling\s*=\s*&config\.vendorUpscaling,\s*\.prepareVendors\s*=\s*quality\.upscale\.has_value\(\)/);
  // The pending result must carry both the reason and the detail from the same failed view.
  assert.match(transport, /if \((\w+) && \1->lastVendorError != UpscaleReason::none\)\s*return Pending\{[^;]*?\1->lastVendorError,\s*\1->lastVendorDetail\}/);
  assert.match(transport, /upscale->policy\.refuse\(failedProvider, failure\.reason, failure\.detail\)/);
  assert.match(transport, /prepareVendor\(\*adapter,[^;]+input\.compositeSnapshot\)/);
  assert.equal((transport.match(/prepareEffects\(\);/g) ?? []).length, 1);
  assert.equal((transport.match(/answer = finish\(unfinished\);|return finish\("Waiting /g) ?? []).length, 2,
    'prepareEffects must be shared by both vendor and built-in FSR paths without duplication');
  assert.equal((transport.match(/view\.reflectionHistory != view\.part->result\(\)/g) ?? []).length, 1,
    'reflection history rebinding must exist in one shared block');
  assert.equal((transport.match(/p\.sky\.createAtmosphere\(/g) ?? []).length, 1,
    'the atmosphere behind an upscaled camera must be made inside the shared prepareEffects block');
  assert.match(transport, /if \(vendor\) \{\s*upPart->submitted\(\{\}\);/);

  // Context destroys vendorOwner last; Display stops vendors before releasing the swap chain.
  const classContext = contextHeader.slice(contextHeader.indexOf('class Context {'));
  assert.match(classContext, /^class Context \{\s*(?:\/\/[^\n]*\n\s*)*std::unique_ptr<VendorSession> vendorOwner;/);
  for (const source of [contextSource, displaySource])
    assert.doesNotMatch(source, /transport-owner\.hpp|TransportOwner::/, 'standalone hosts must link without vendor transport');
  assert.match(transport, /\.startVendors = d3d12::PipelineVendors::start/);
  assert.ok(contextSource.indexOf('vendorOwner = choice.startVendors(') > 0 &&
            contextSource.indexOf('vendorOwner = choice.startVendors(') < contextSource.indexOf('CreateDXGIFactory2('));
  assert.match(displaySource, /Display::~Display\(\)\s*\{[^}]*->stopVendors\(\)/);
  assert.match(transport, /if \(!bytes && !live\) continue;/);

  // The scene with both effects providers has a private commit guard of its own, and a higher one on the software adapter.
  assert.match(refusals, /Bounds bounds\(scene=="vendor-effects", software\)/);
  assert.match(refusals, /defaultPrivateLimit = 448 \* mib/);
  assert.match(refusals, /privateLimit\(!effects \? defaultPrivateLimit : software \? softwareEffectsPrivateLimit : effectsPrivateLimit\)/);
  assert.match(refusals, /\beffectsPrivateLimit = 512 \* mib/);
  assert.match(refusals, /softwareEffectsPrivateLimit = 896 \* mib/);
  assert.match(refusals, /nativeLimit = 512 \* mib, combinedLimit = 960 \* mib/);
  assert.match(refusals, /memory\.bytes <= nativeLimit && fixture\.trace\.memoryPeak <= combinedLimit/);
  // Both effects fixtures use a window, even when no swap-chain proxy attaches.
  assert.match(refusals, /effects\.lastPass = readback;/);
  assert.match(refusals, /if \(readback\) readback->arm\(\);\s*pipeline->draw\(/);
  assert.match(refusals, /requireNoGrowth\(memBefore, player\.pipeline->memory\(\)\);[\s\S]*?player\.draw\(false, &capture\)[\s\S]*?requireNonBlankPicture\(capture\.save\(/);

  // Refusal harness and CI matrix cover the vendor scenes without changing the starter.
  assert.match(refusals, /#define NOMINMAX/);
  assert.match(refusals, /anyPreparing\|=pipeline->upscaleState\(i\)\.preparing/);
  assert.match(refusals, /AMD-only path unexpectedly attached a swap-chain proxy/);
  assert.match(refusals, /DLSS vendor history/);
  assert.match(refusals, /AMD vendor history/);
  assert.match(refusals, /steadyFrames = 60, softwareSteadyFrames = 3;/);
  assert.match(refusals, /ResourceWatch::steady = true;\s*for \(unsigned i=0;i<\(software \? softwareSteadyFrames : steadyFrames\);\+\+i\) state = player\.draw\(\);/);
  assert.match(refusals, /if \(ResourceWatch::allocations\.load\(\)!=allocsBefore\)\s*throw std::runtime_error\("Steady vendor-effects frame allocated GPU resources: " \+ made\);/);
  assert.match(refusals, /The built-in FSR starts again in a steady frame/);
  // The library's step sends the scene, so what the scene reads of the occlusion test is written before it.
  assert.match(transport, /if \(vendor\) \{\s*closeTest\(\);[\s\S]*?upPart->evaluateVendor\(/);
  assert.match(refusals, /With a vendor the occlusion test changes the picture of frame /);
  assert.match(refusals, /if \(use\.bytes > bytes\)\s*throw std::runtime_error\("Steady vendor-effects frame grew GPU memory: "/);
  assert.match(refusals, /DLSS unexpectedly received AMD mask planes/);
  assert.match(refusals, /sky\.highClouds\.cirrus = \.7f;/);
  assert.match(refusals, /openSkyState\(\)\.cloudsComing/);
  assert.match(refusals, /effectsWidth = 384, effectsHeight = 216/);
  assert.match(refusals, /Upscale cloud constants/);
  assert.match(workflow, /"examples\/kit-check"[^\n]*"-DENGINE_ENABLE_STREAMLINE=ON"/);
  assert.match(workflow, /"examples\/kit-check"[^\n]*"-DENGINE_ENABLE_FSR_SIGNED=ON"/);
  assert.match(workflow, /"examples\/kit-check"[^\n]*"-DENGINE_UPSCALE_TESTING=ON"/);
  assert(!/"examples\/starter\/template"[^\n]*ENGINE_UPSCALE_TESTING/.test(workflow),
    'starter template must not enable ENGINE_UPSCALE_TESTING');
  assert(!workflow.includes('Check vendor upscaling transport with WARP'),
    'vendor scenes belong in the refusals matrix, not a separate step inside direct3d12');
  for (const scene of ['vendor-startup', 'vendor-amd', 'vendor-prepare', 'vendor-encode', 'vendor-lost',
                       'vendor-views', 'vendor-mode', 'vendor-targets', 'vendor-hidden', 'vendor-off',
                       'vendor-missing-file', 'vendor-wrong-file', 'vendor-foreign-card', 'vendor-memory-refused',
                       'vendor-effects']) {
    assert(workflow.includes(scene), `upscaling.yml missing ${scene}`);
  }
});
