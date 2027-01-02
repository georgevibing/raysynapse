import assert from 'node:assert/strict';
import { readFileSync, readdirSync } from 'node:fs';
import test from 'node:test';

// Clouds of an open sky shade the sun and the moon. A program that adds this light somewhere has to ask for that shade, or a room
// under a closed deck gets the bounce of full sunshine. So every shader that names the light is in this list.
const folder = new URL('../raysynapse/device/shaders/', import.meta.url), light = /frame\.radiance\.(rgb|xyz)/;
const known = {
  'air-light.slang': 'airSun() for fog, smoke and rain, which ask cloudSun()',
  'bounce.slang': 'cloudLeft',
  'diffuse.slang': 'UNDER_CLOUDS',
  'fog.slang': 'cloudSun(',
  'transport-light.slang': 'sunReaches(',
  'transport.slang': 'airSunShare(',
  'resolve-input.slang': 'a value for the resolve of a host',
  'atmosphere.slang': 'never with an open sky', 'forward.slang': 'never with an open sky', 'queries.slang': 'never with an open sky',
};

test('what the sun lights asks for the shade of clouds', () => {
  const read = (name) => readFileSync(new URL(name, folder), 'utf8'), named = readdirSync(folder).filter((name) => name.endsWith('.slang') && light.test(read(name)));
  assert.deepEqual(named.sort(), Object.keys(known).sort(), 'A shader that names the light of the sun is new or gone. See how it asks for the shade');
  for (const [name, word] of Object.entries(known)) if (!word.includes(' ')) assert.ok(read(name).includes(word), `${name} asks for the shade`);
  for (const name of ['fog-passes.slang', 'volume-light.slang', 'weather-rain.slang']) assert.ok(read(name).includes('airSun()') && read(name).includes('cloudSun('), `${name} asks for the shade`);
  const added = read('diffuse.slang').split('\n').filter((line) => /=frame\.radiance\.rgb\*/.test(line));
  assert.equal(added.length, 3, 'It finds the sun at the hits of rays');
  assert.ok(added.every((line) => line.includes('UNDER_CLOUDS(')), 'All of them stand under clouds');
  assert.match(read('ambient-occlusion.slang'), /light\+=direct UNDER_CLOUDS\(/);
});

test('a partially lit normal map keeps the full directional footprint and its shadow', () => {
  const shader = readFileSync(new URL('transport.slang', folder), 'utf8');
  const start = shader.indexOf('#define FILTER_VISIBLE_SUN');
  const end = shader.indexOf('#undef FILTER_VISIBLE_SUN', start);
  assert.ok(start > 0 && end > start);
  const path = shader.slice(start, end);
  assert.match(path, /float sunShare=1\.;/); // Shadow bypass, including a light meter.
  const contact = path.indexOf('open=min(open,traced');
  const visibility = path.indexOf('sunShare=open;');
  const filter = path.indexOf('if(sunShare!=0. &&');
  assert.ok(contact > 0 && contact < visibility && visibility < filter);
  assert.match(path.slice(filter), /direct=key\*keyFootprint\([^;]+\)\*sunShare;/);
  const mesh = readFileSync(new URL('mesh.slang', folder), 'utf8');
  const footprint = mesh.slice(mesh.indexOf('float3 keyFootprint(')).split('return sum')[0];
  assert.match(footprint, /const int dim=5;/);
  const option = mesh.slice(mesh.lastIndexOf('float3 keyFootprint(')).split('\n}')[0];
  assert.match(option, /if\(all\(extent<=.68\)\)\s+return integrateSun<3>/);
  assert.match(option, /return integrateSun<5>\(s,a,normal,tangent,st,du,dv,/);
  assert.match(footprint, /normalMap\.SampleGrad\(/);
  assert.match(footprint, /orm\.SampleGrad\(/);
});

test('the temporal edge filter accepts just the packed modes from 8 through 11', () => {
  const schedule = readFileSync(new URL('../raysynapse/device/passes/temporal.hpp', import.meta.url), 'utf8');
  assert.match(schedule, /bool recoversEdges\(float packed\)\s*{\s*return packed >= 8 && packed < 12;/);
});

test('sky recovery requires a confirmed blocker and preserves the lamp and lock lanes', () => {
  const read = name => readFileSync(new URL(name, folder), 'utf8');
  assert.match(read('../CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY "[^"]+" OFF\)/);
  assert.match(read('../compile.cmake'), /RAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY AND shaderTarget STREQUAL "dxil" AND\s+NOT RAYSYNAPSE_EXPERIMENTAL_PANEL_GI/);
  const driver = read('../d3d12/transport.cpp');
  assert.match(driver, /atPoints.probes && samples == 1 && passes::temporal::Feedback::recoversEdges\(frame\.finishBloom\.w\) &&\s+frame.reserved\[0\].w == 0 && !reflecting\)\s+numbers.view.temporal.z = 1/);
  const point = read('light-points.slang');
  assert.match(point, /occlusion.temporal.z>0\..*pointData\[base\+3u\]==0u/);
  assert.match(point, /if\(id<miss-1u && gap>0\. && original>0\.\)/);
  assert.match(point, /all\(code.xyz==0u\)\) code.x=f32tof16\(blocked\)/);
  const grid = read('diffuse-grid.slang');
  assert.match(grid, /if\(GRID\[base\+3u\]==0u\)[^}]+hue&=0xff000000u/);
  assert.match(grid, /float corrected=fieldBend\(.*\)\.w;/);
  assert.match(read('transport-output.slang'), /blockedSky>0\. && !widened && a.surface.w==0\.[^;]+o.motion.z!=-2\.[^;]+o.hdr.a=-min\(blockedSky,65000\.\)/);
});

test('a negative sky estimate survives packing and never enters colour feedback', () => {
  const temporal = readFileSync(new URL('temporal.slang', folder), 'utf8');
  assert.match(temporal, /clamp\(v,float4\(0\.,0\.,-65000\.,-65000\.\),65000\.\)/);
  assert.match(temporal, /if\(prior.x<=1\.\) priorSky\+=w\*max\(0\.,-prior.z\)\*exposureRatio/);
  assert.match(temporal, /if\(result.detail.x>1\.\) result.detail.z=surround;\s+else if\(separateSky && support>\.999 && !contour && !open/);
  const resolve = readFileSync(new URL('resolve.slang', folder), 'utf8');
  const history = resolve.indexOf('o.history=float4(value,storedDepth)');
  const correction = resolve.indexOf('if(blockedSky>0. && !programPixel)');
  const optics = resolve.indexOf('if(!programPixel && opticsActive())');
  assert.ok(history > 0 && history < correction && correction < optics);
  assert.match(resolve.slice(correction, optics), /value\*=saturate\(1\.-blockedSky/);
});

test('adaptive display is an opt-in with private scratch per eligible D3D12 view', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE "[^"]+" OFF\)/);
  const out = read('d3d12/adaptive-resolve.hpp');
  assert.match(out, /boundedRoot && count >= 50 && count <= 65535/);
  assert.match(out, /4 \* \(count \+ 65 \* \(count \/ 50\)\)/);
  assert.match(out, /tileLists\.at\(slot\)\.Reset\(\)/);
  assert.match(out, /list\.Dispatch\(x \* y \/ 50, 1, 1\)/);
  const host = read('d3d12/transport.cpp');
  assert.match(host, /adaptive\.acceptsTiles\(viewWidth, viewHeight\) && packet\.recoverEdges/);
  assert.match(host, /revisit && passes::temporal::Feedback::recoversEdges\(frame\.finishBloom\.w\) && frame\.temporal\.x > 0/);
  // Instead of the display program that all graphics APIs share.
  assert.match(host, /#ifdef RAYSYNAPSE_EXPERIMENTAL_ADAPTIVE_RESOLVE\s*\.own = \[&\] \{[^#]*if \(adaptive\.revisit\([^#]*return false;\s*\},\s*#endif/);
  const shader = read('shaders/adaptive-resolve.slang');
  assert.doesNotMatch(shader, /RWTexture|RayQuery/);
  assert.match(shader, /uint k=n\/50/);
  assert.match(shader, /uint address=count\+count\/50\+group\.x\*64/);
  assert.match(shader, /if\(any\(pixel>=size\)\) return/);
  assert.match(shader, /clamp\(shift,min\(0\.,step\),max\(0\.,step\)\)/);
  assert.match(read('shaders/output.slang'), /address-256u\+\(p\.y%8\)\*8\+p\.x%8/);
});

test('padded tiles fit two 16-bit counters and disjoint sample ranges even with equal scores', () => {
  for (const [width, height, budget] of [[80, 40, 1], [73, 35, 1], [960, 540, 163], [1920, 1080, 648], [2040, 2056, 1310]]) {
    const n = Math.ceil(width / 8) * Math.ceil(height / 8);
    assert.equal(Math.floor(n / 50), budget);
    for (const key of [() => 0, i => i % 2, i => i * 19 % 256]) {
      const tiles = Array.from({ length: n }, (_, i) => i);
      const best = tiles.slice().sort((i, j) => key(j) - key(i) || i - j).slice(0, budget);
      const cut = key(best.at(-1)), bins = new Uint32Array(256);
      for (let lane = 0; lane < 256; lane++) {
        const lo = Math.floor(lane * n / 256), hi = Math.floor((lane + 1) * n / 256);
        for (let i = lo; i < hi; i++) bins[lane] += key(i) > cut ? 1 : key(i) === cut ? 65536 : 0;
      }
      const above = bins.reduce((a, b) => a + b, 0) & 65535;
      const selected = new Array(budget);
      let packed = 0;
      for (let lane = 0; lane < 256; lane++) {
        let gt = packed & 65535, eq = packed >>> 16;
        for (let i = Math.floor(lane * n / 256); i < Math.floor((lane + 1) * n / 256); i++) {
          if (key(i) > cut) selected[gt++] = i;
          else if (key(i) === cut && eq < budget - above) selected[above + eq++] = i;
        }
        packed += bins[lane];
      }
      assert.ok(packed <= 0xffffffff);
      assert.deepEqual(selected.sort((a, b) => a - b), best.sort((a, b) => a - b));
      assert.equal(n + budget + 64 * (selected.length - 1) + 63, n + 65 * budget - 1);
    }
  }
});

test('fixed width ballots keep ties in raster order and separate confidence from the address', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('d3d12/adaptive-resolve.hpp'), /lanes.WaveOps && lanes.WaveLaneCountMin == 32 &&\s+lanes.WaveLaneCountMax == 32/);
  assert.match(read('d3d12/adaptive-resolve.hpp'), /fixed32 \? "adaptive-selectWave.dxil" : "adaptive-selectTiles.dxil"/);
  assert.match(read('shaders/output.slang'), /address&=0xfffffu/);
  assert.match(read('shaders/adaptive-resolve.slang'), /WaveActiveBallot\(j<n && key==cut\)/);
  for (const n of [50, 511, 512, 513, 8160, 32400, 65535]) {
    const k = Math.floor(n / 50);
    for (const step of [0, 32, 73]) {
      const tiles = Array.from({ length: n }, (_, i) => i);
      const scores = tiles.map(i => ((i % 1024) << 20) | (i * step & 255));
      const key = i => scores[i] & 255;
      const best = tiles.slice().sort((i, j) => key(j) - key(i) || i - j).slice(0, k);
      const cut = key(best.at(-1)), masks = new Uint32Array(4096);
      // Process the sixteen waves in reverse order, even on a partial final strip.
      for (let wave = 15; wave >= 0; --wave) {
        for (let start = wave * 32; start < n; start += 512) {
          for (let i = start; i < Math.min(n, start + 32); i++) {
            if (key(i) >= cut) masks[start / 16 + Number(key(i) === cut)] |= 1 << (i % 32);
          }
        }
      }
      const lists = [[], []];
      masks.forEach((bits, i) => {
        while (bits) {
          lists[i % 2].push((i >>> 1) * 32 + 31 - Math.clz32(bits & -bits));
          bits &= bits - 1;
        }
      });
      const selected = lists[0].concat(lists[1]).slice(0, k);
      assert.deepEqual(selected.sort((a, b) => a - b), best.sort((a, b) => a - b));
      selected.forEach((i, j) => {
        const address = 256 + n + k + j * 64;
        const word = (scores[i] & 0xfff00000) | address;
        assert.equal(word >>> 20, i % 1024);
        assert.equal(word & 0xfffff, address);
        assert.ok(address - 256 + 63 < n + k * 65);
      });
    }
  }
});

test('directional contact reuse needs a filled receiver, valid histories and no emitters', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_CONTACT_REUSE "[^"]+" OFF\)/);
  const host = read('d3d12/transport.cpp');
  assert.match(host, /queryContact && atPoints.probes && samples == 1 && !reflecting && numbers.temporal.z > 0/);
  assert.match(host, /frame.temporal.x > 0 && passes::temporal::Feedback::recoversEdges\(frame\.finishBloom\.w\)/);
  // The step of the points comes first, and no step hands the changed lens to another one.
  assert.match(read('passes/frame-order.hpp'), /Rule\{points, ambient, every, /);
  assert.match(host, /std::same_as<decltype\(numbers\), detail::OcclusionFrame&>\)[^;]+numbers\.control\.x = -1\.f;/);
  assert.match(read('passes/frame-steps.hpp'), /case Step::nextAmbient: \{[^}]*auto lens = field\.pending\(\)\.lens\([^}]*own\.adjust\(lens\);[^}]*scene::ambientOcclusion\(view, content\.work, field, lens,/);
  const query = read('shaders/ambient-occlusion.slang');
  assert.match(query, /occlusion.control.x<0. && lightSet\[base\+3u\]==0u/);
  assert.match(query, /field=fromPoint\(pointStart\(\)\+pointStride\*index,n\)/);
  assert.match(query, /field=fieldLight\(base,p,n,v,1.e9\)/);
  assert.match(query, /FieldLight seen=fieldLight\(base,at,facing,-d,.9\*distance\)/);
});

test('light-point reuse requires a nearby backing surface and the stock D3D12 blend', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS "[^"]+" OFF\)/);
  assert.match(read('compile.cmake'), /EXPERIMENTAL_BLEND_POINTS AND shaderTarget STREQUAL "dxil" AND\s+NOT RAYSYNAPSE_EXPERIMENTAL_PANEL_GI AND name MATCHES "\^grid-physical/);
  const host = read('d3d12/transport.cpp');
  assert.match(host, /bool fitView = passes::temporal::Feedback::recoversEdges\(frame\.finishBloom\.w\);/);
  assert.match(host, /allowFit = pointsDrawn && !inspect && samples == 1 && !reflecting && fitView;/);
  // The word belongs to this draw alone. Every other list brings its own, which only says that the holes are cut already.
  assert.match(host, /#ifdef RAYSYNAPSE_EXPERIMENTAL_BLEND_POINTS\s+(?:\/\/[^\n]*\s+)*if \(look == Look::blended && program\.shader < 0\) \{/);
  assert.match(host, /return \{programs\(look\), \{\.cutDone = allowFit \? 4u : 0u\}\};\s+\}\s+#endif/);
  assert.match(host, /return \{set, \{behind && program\.shader >= 0, front\}\};/);
  assert.match(host, /words\.cutDone = words\.cutDone;/); // Each material takes the word of its list as it is.
  assert.match(read('d3d12/draws.hpp'), /struct DrawWords \{\s+UINT cutDone = 0, points = 0;/);
  assert.match(read('shaders/transport-lighting.slang'), /command.cutDone==4u && a.surface.w<0. && a.detail.w==0. && lightSet\[base\+3u\]==0u/);
  assert.match(read('shaders/transport-lighting.slang'), /if\(backed\) search=false;\s+\}\s+\[branch\] if\(search\) field=fieldLight/);
  const points = read('shaders/points.slang');
  assert.match(points, /if\(want<=0\.\) return 0\.;\s+float behind=view.parallel\?has-want:1\.\/has-1\.\/want;/);
  assert.match(points, /smoothstep\(-\.002,-\.001,behind\)\*\(1\.-smoothstep\(\.03,\.05,behind\)\)/);
  assert.match(points, /smoothstep\(\.8,\.96,facing\)/);
  assert.match(read('shaders/diffuse-grid.slang'), /backed=weights>\.005/);
  // A 2 m gap at grazing incidence passes the old perpendicular 3 cm test.
  assert.ok(.01 * 2 < .03);
  const ramp = (a, b, x) => {
    const t = Math.min(1, Math.max(0, (x - a) / (b - a)));
    return t * t * (3 - 2 * t);
  };
  for (const parallel of [false, true]) {
    const key = d => parallel ? d : 1 / d;
    const support = (wanted, z, facing) => {
      if (wanted <= 0 || z <= 0) return 0;
      const gap = parallel ? z - wanted : 1 / z - 1 / wanted;
      return ramp(-.002, -.001, gap) * (1 - ramp(.03, .05, gap)) * ramp(.8, .96, facing);
    };
    assert.equal(support(key(5), key(5.016), 1), 1);
    assert.ok(Math.abs(support(key(5), key(5.04), 1) - .5) < 1e-10);
    for (const [d, z, facing] of [[5, 7, 1], [5, 4.99, 1], [5, 5, .8], [5, 0, 1], [-1, 5, 1]])
      assert.equal(support(key(d), z ? key(z) : 0, facing), 0);
  }
});

test('the narrow sky rim trial needs two witnessed hits in the sky-history pass', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_SKY_RIM "[^"]+" OFF\)/);
  assert.match(read('compile.cmake'), /list\(APPEND options -DRAYSYNAPSE_EXPERIMENTAL_SKY_HISTORY=1\)\s+if\(RAYSYNAPSE_EXPERIMENTAL_SKY_RIM AND name STREQUAL "point-probes"\)/);
  const s = read('shaders/light-points.slang');
  const begin = s.indexOf('#ifdef RAYSYNAPSE_EXPERIMENTAL_SKY_RIM');
  const code = s.slice(begin, s.indexOf('#endif', begin));
  assert.match(code, /!query && id<miss-1u && ratio<\.5 && occlusion.temporal.z>0/);
  assert.match(code, /tilt>=\.5\*width && tilt<width && mean<1\.\/64\. && reach>4\.\*spacing/);
  assert.match(code, /pointData\[base\+3u\]==0u/);
  assert.match(code, /float limit=\.5\*reach;[\s\S]*side,limit,192u,false,true/);
  assert.match(code, /if\(other<miss-1u\) \{[\s\S]*skySupport\(place,d\)[\s\S]*original=min\(original,tighter\)/);
  assert.doesNotMatch(code, /blocked\s*=/);
  // D and the component of the normal perpendicular to it form the sample plane.
  // The second ray must turn towards the lit hemisphere, including near the edge.
  for (const width of [.01, .12, .524, .8])
    for (const ratio of [.5, .9, .999]) {
      const tilt = width * ratio;
      const second = (tilt + width * Math.sqrt(1 - tilt * tilt)) / Math.sqrt(1 + width * width);
      assert.ok(second > tilt && second <= 1);
    }
});

test('Native grid scheduling preserves the shadow fallback, both point layers and the view request', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /option\(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE "[^"]+" OFF\)/);
  assert.match(read('compile.cmake'), /EXPERIMENTAL_GRID_SCHEDULE AND shaderTarget STREQUAL "dxil" AND\s+NOT RAYSYNAPSE_EXPERIMENTAL_PANEL_GI AND name MATCHES "\^\(bare-\|points-\)\?grid-physical\(-occlusion\)\?-center-pages-ps\$"/);
  const host = read('d3d12/transport.cpp');
  assert.match(host, /#ifdef RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE[^#]+fitView \|= profile.temporalScale == TemporalScale::native && packet.temporal.scale == TemporalScale::native &&\s+packet.temporal.width == viewWidth && packet.temporal.height == viewHeight;/);
  const path = read('shaders/transport.slang');
  assert.match(path, /defined\(SUN_ROWS\) && defined\(PHOTOMETRIC\) && defined\(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE\)\s+#define DEFER_GRID_SUN/);
  assert.match(path, /#ifndef DEFER_GRID_SUN\s+direct\*=open;/);
  assert.match(path, /#ifdef DEFER_GRID_SUN\s+else \[branch\] if\(sunShare!=0\.\)\s+direct=key\*litSurface\(s,a,v,frame.direction.xyz\)\*sunShare;/);
  assert.match(read('shaders/diffuse-grid.slang'), /defined\(RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE\) && defined\(BARE_CAMERA\)[^#]+group<8u;group\+=2u\)[^#]+col<2u;\+\+col\) \{\s+uint k=group\+col;/);
});

test('Only scheduled single-sample point reads change the contact loop', () => {
  const compile = readFileSync(new URL('../compile.cmake', folder), 'utf8');
  const rule = compile.match(/EXPERIMENTAL_GRID_SCHEDULE AND shaderTarget STREQUAL "dxil" AND\s+NOT RAYSYNAPSE_EXPERIMENTAL_PANEL_GI AND\s+name MATCHES "([^"]+)"\)\s+list\(APPEND options -DRAYSYNAPSE_SCHEDULE_POINT_READS=1\)/);
  assert.ok(rule);
  const target = new RegExp(rule[1]);
  for (const name of ['ambient-occlusion-point-filter', 'ambient-occlusion-point-query', 'point-probes', 'diffuse-field-trace']) {
    assert.ok(target.test(name));
    assert.ok(!target.test(name + '4'));
  }
  for (const name of ['ambient-occlusion-point-rays', 'ambient-occlusion-filter', 'diffuse-field'])
    assert.ok(!target.test(name));
  const contact = readFileSync(new URL('ambient-occlusion.slang', folder), 'utf8');
  assert.match(contact, /#ifdef RAYSYNAPSE_SCHEDULE_POINT_READS\s+\[ForceUnroll\]\s+#else\s+\[loop\]\s+#endif\s+for\(uint k=0u;k<8u;\+\+k\)/);
});

test('The four shifted masks cover exactly the twelve outer taps of each child', () => {
  const shader = readFileSync(new URL('temporal.slang', folder), 'utf8');
  const code = shader.match(/uint outer=(0x[\da-f]+)u<<uint\(i%2\+5\*\(i\/2\)\);/);
  assert.ok(code);
  assert.match(shader, /\(validMask&outer\)==outer && support>\.99999/);
  for (let i = 0; i < 4; ++i) {
    const x = i % 2, y = i >> 1;
    const mask = Number(code[1]) << (x + y * 5);
    let border = 0;
    for (let j = 0; j < 16; ++j) {
      const col = j % 4, row = j >> 2;
      if (col === 0 || col === 3 || row === 0 || row === 3) border |= 1 << (x + col + (y + row) * 5);
    }
    assert.equal(mask, border);
    for (let k = 0; k < 25; ++k) {
      const missingOne = 0x1ffffff ^ (1 << k);
      assert.equal((mask & missingOne) === mask, !(border & (1 << k)));
    }
  }
});

test('The optional front shader needs live points, uncoated stock draws and no local lights', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('compile.cmake'), /name STREQUAL "grid-physical-occlusion-center-pages-ps"\)\s+raysynapse_shader\(front [^)]*-DBARE_CAMERA=1 -DRAYSYNAPSE_GRID_FRONT=1\)/);
  const host = read('d3d12/transport.cpp');
  assert.match(read('scene-programs.cpp'), /Version only\{\.points = true, \.bare = true\};\s+if \(of\.traits\.points == Points::file && !q\.upscale && q\.sceneSamples == 1 && staged\(names\.pixel\(Look::behind, stock, only\)\)\)/);
  assert.match(host, /const auto\* const points = states\.programs->find\(Look::behind, \{\}, \{\.points = true, \.bare = true\}\);\s+if \(front && behind && program\.shader < 0 && points && sunOnly && !reflecting && !inspect && frame.reserved\[0\].x <= 0 &&\s+glm::all\(glm::lessThanEqual\(glm::vec3\(frame.pointIntensity\), glm::vec3\(0\)\)\) &&\s+std::ranges::all_of\(run,[^;]*!standing\.any\(\) \|\| standing\.bin\(id\) == clusters::NONE[^;]*packet.instances\[id\].detail\) == glm::vec3\(0\);\s+\}\)\)\s+return \{points, \{\.points = 1\}\};\s+#endif/);
  assert.match(host, /const bool behind = look == Look::behind \|\| look == Look::recordBehind, front = pointsDrawn && \(behind \|\| look == Look::skin\);/);
});

test('Scheduled points fetch visibility first and retain blocked support', () => {
  const read = path => readFileSync(new URL(path, folder), 'utf8');
  assert.match(read('transport.slang'), /#ifdef RAYSYNAPSE_GRID_FRONT[^#]*bool widened=false;[^#]*#else\s+float2 acrossX=ddx/);
  const grid = read('diffuse-grid.slang');
  assert.match(grid, /#if defined\(RAYSYNAPSE_SCHEDULE_POINT_READS\) && !defined\(DIFFUSE_FIELD\)[^#]*planes\[j\]=GRID\[/);
  assert.match(grid, /float support=w;\s+w\*=visibility\.y;\s+#if defined\(RAYSYNAPSE_SCHEDULE_POINT_READS\) && !defined\(DIFFUSE_FIELD\)[^#]*if\(w==0\.\) \{\s+weights\+=support;\s+continue;\s+\}\s+#endif\s+float2 a=fieldHalf/);
});

test('Depth-only pages use the same transform and keep the original coverage path for uncertain alpha', () => {
  const read = path => readFileSync(new URL('../' + path, folder), 'utf8');
  assert.match(read('CMakeLists.txt'), /if\(WIN32 AND NOT groupedBindings AND RAYSYNAPSE_EXPERIMENTAL_GRID_SCHEDULE AND NOT RAYSYNAPSE_EXPERIMENTAL_PANEL_GI\)\s+raysynapse_shader\(solidPage [^)]*vsSolidPage vertex -DPAGE_CAST=1 -DSOLID_PAGE=1\)/);
  assert.match(read('shaders/shadow-pages.slang'), /vsSolidPage\([^{}]+\{\s+return vertex\(v,id,pageVP\.matrix\)\.clip;/);
  const host = read('d3d12/transport.cpp');
  const listed = read('scene-programs.cpp');
  assert.match(listed, /if \(casts && of\.traits\.solidPages && \(!of\.traits\.positions \|\| \(points && staged\(/);
  assert.match(listed, /case Look::depth:\s+case Look::solidPage:\s+return \{\};/);
  assert.match(host, /solidPageInputs = quality.shadowPages && !quality.materialMaps && !quality.skinning && !quality.computeBend &&\s+std::ranges::none_of\(scene.textures,[^;]*rgba16f; \}\) &&\s+std::ranges::all_of\(scene.vertices,[^;]*vertex.color.a >= 0;/);
  assert.match(host, /if \(!change.vertices.empty\(\) \|\| !change.textures.empty\(\)\)\s+solidPageInputs = false;/);
  // A run in which each object is known to be whole or cut names its holes. The step uses the program without coverage for no other run.
  assert.match(host, /if \(program\.shader < 0 && states\.has\(Look::solidPage\) && solidPageInputs && !standing\.any\(\) &&\s+std::ranges::all_of\(run,[^;]*packet\.instances\[id\]\.base\.a >= 0; \}\)\)\s+return &casterHoles;\s+#endif\s+return nullptr;/);
  assert.match(host, /const detail::Holes casterHoles\(packet\.instances\);/);
  assert.equal(host.split('casterHoles;').length, 2);
  const step = read('passes/page-steps.hpp');
  assert.match(step, /if \(const auto\* const holes = view\.holes\(shader, run\)\)\s+return detail::splitCoverage\(run, \*holes, rhi::Look::solidPage, rhi::Look::page, [^;]*;\s+\}\);\s+draw\(view, to, rhi::Look::page, shader, run, list\);/);
  assert.equal(step.split(', rhi::Look::solidPage').length, 2);
});
