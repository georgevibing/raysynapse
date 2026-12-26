import {readdirSync} from 'node:fs';
import {data, head, icon, logo, brand, foot, repo, release, site, version, worlds} from './layout.mjs';

// The landing page. AGENTS.md fixes its sections, its order and its word budget.
// Every picture is a frame from a running player. Say more in a guide, not here.
const recipes = readdirSync('docs/recipes').filter(file => file.endsWith('.md') && file !== 'index.md').length;
const draws = [
  ['Light', 'A sun with soft shadows, hundreds of lamps, fog, reflections and bounce light.', 'sun-shadows'],
  ['Image', 'Automatic exposure, HDR screens, bloom and smooth edges.', 'exposure'],
  ['Materials', 'Metal, glass, cloth and skin. Write your own surfaces in Slang.', 'shaders'],
  ['Characters', 'Skeletons, blending and foot placement. Crowds on the GPU.', 'animation-graph'],
  ['Worlds', 'Build levels in Blender. Add terrain, streaming and particles.', 'levels'],
  ['Game kit', 'Cameras, sound, text, keyboard, gamepads and touch, with live reload.', 'starter'],
];
const plays = [
  ['?world=flats&amp;variant=film', 'media/flats-film.webp', 'A driver with a ponytail stands before a large, low sun. Its light catches the hair, and the clouds are out of focus', 'Salt Flats', 'Real lenses, soft focus and clean cuts. It plays live.', 'A film'],
  ['night-shift/?pipeline', 'media/night-shift-salute.png', 'A clockwork clerk salutes in a station hall as a night train leaves', 'Night Shift', 'Find the key. Clear the line. Catch the 23:07.', 'A game'],
  ['last-coal/?hearth&amp;scatter&amp;refraction&amp;water&amp;shore', 'media/last-coal.webp', 'A wood fire in an iron bowl, reflected in water between cobbles', 'The Last Coal', 'Fire, smoke and wet stone.', 'Experimental'],
  ['viewer/', 'media/viewer.webp', 'A rangefinder camera in the model viewer', 'Model viewer', 'Drop in your own model.', 'A tool'],
  ['tidal-relay/', 'media/tidal-relay.webp', 'A tug tows buoys past a lighthouse on a bright reef, seen from above', 'Tidal Relay', 'Tow the buoys home before the tide turns.', 'A game'],
];

// How a project gets RaySynapse, by language. The first language and the first way are chosen when the page opens.
// A new binding is one row here and its logo in layout.mjs. The C++ package is not in the central registries,
// so its commands bring the recipe of the release along. sdk.yml runs them as they stand here.
const clone = `git clone --depth 1 -b v${version} ${repo}`;
export const installs = [
  ['TypeScript', 'typescript', [
    ['npm', 'npm', ['npm install raysynapse'], 'TypeScript guide', 'docs/typescript/'],
  ]],
  ['C++', 'cplusplus', [
    ['vcpkg', 'vcpkg', [clone, 'vcpkg install raysynapse --overlay-ports=raysynapse/ports'], 'vcpkg guide', 'docs/distribution/#start-with-vcpkg'],
    ['Conan', 'conan', [clone, 'conan create raysynapse/packaging/conan -s compiler.cppstd=23 -c tools.cmake.cmaketoolchain:generator=Ninja --build=missing'], 'Conan guide', 'docs/distribution/#conan-2'],
  ]],
];
// Radio buttons, so the choice works with the keyboard and without the script. One way alone is not a choice.
const tabs = (kind, group, rows) => `<div class="tabs ${kind}" style="--n:${rows.length}">${rows.map(([name, mark, body], i) =>
  (rows.length > 1 ? `<label><input type="radio" name="${group}" autocomplete="off"${i ? '' : ' checked'}>${logo(mark)}${name}</label>` : `<span class="only">${logo(mark)}${name}</span>`) +
  `<div class="tab">${body}</div>`).join('')}</div>`;
const command = (name, lines, guide, href) => `<div class="command"><pre${lines.length > 1 ? ` tabindex="0" aria-label="Commands for ${name}"` : ''}><code>${lines.map(line => `<span class="ln">${line}</span>`).join('')}</code></pre>
<button class="copy" type="button" aria-label="Copy the ${name} command${lines.length > 1 ? 's' : ''}">${icon('copy')}<span aria-live="polite">Copy</span></button></div>
<a class="more" href="${href}">${guide}</a>`;
const install = () => `<div class="install" role="group" aria-label="Install RaySynapse">
${tabs('langs', 'language', installs.map(([language, mark, ways]) => [language, mark,
  tabs('ways', mark, ways.map(([name, sign, lines, guide, href]) => [name, sign, command(name, lines, guide, href)]))]))}
</div>`;

// Each word of the headline rises from behind its own baseline when the page opens.
const rise = words => words.map((word, i) => `<span class="w" style="--i:${i}"><span>${word}</span></span>`).join(" ");

export function home() {
 const about = 'RaySynapse is an open-source C++ renderer for real-time 3D games. Write your game once. Ship it to Windows and to the browser with WebGPU. Made for AI agents.';
 const sizes = '(max-width: 580px) 100vw, (max-aspect-ratio: 1/1) 160vw, 100vw';
 return head('RaySynapse: open-source C++ renderer for real-time 3D games', './', 'home', about, {path: '', extra:
  `<link rel="preload" as="image" href="media/choir.webp" imagesrcset="media/choir-small.webp 960w, media/choir.webp 1920w" imagesizes="${sizes}" fetchpriority="high">
<link rel="alternate" type="text/plain" href="llms.txt" title="RaySynapse for language models">
` + data([
  {'@type': 'WebSite', '@id': site + '#site', name: 'RaySynapse', url: site, description: about, inLanguage: 'en'},
  {'@type': 'SoftwareSourceCode', '@id': site + '#code', name: 'RaySynapse', description: about, url: site, codeRepository: repo,
   programmingLanguage: ['C++23', 'Slang'], runtimePlatform: ['Windows (Direct3D 12)', 'Web browsers (WebGPU)'], license: 'https://opensource.org/license/mit',
   version, image: site + 'media/share.jpg', keywords: 'renderer, real-time 3D, game rendering, C++23, WebGPU, Direct3D 12, Slang, glTF, AI agents'},
  {'@type': 'SoftwareApplication', '@id': site + '#app', name: 'RaySynapse', applicationCategory: 'DeveloperApplication', applicationSubCategory: '3D game renderer',
   operatingSystem: 'Windows, Web', softwareVersion: version, url: site, downloadUrl: release, softwareHelp: site + 'docs/', isAccessibleForFree: true,
   offers: {'@type': 'Offer', price: '0', priceCurrency: 'USD'}, license: 'https://opensource.org/license/mit', screenshot: site + 'media/share.jpg',
   featureList: ['Sun shadows, many lights, fog, reflections and indirect light', 'Automatic exposure, HDR output and bloom', 'Metal, glass, cloth and skin materials with custom Slang shaders',
    'Skeletal animation, blending and foot placement', 'Levels from Blender, terrain, streaming and particles', 'One C++ game for Windows Direct3D 12 and browser WebGPU', 'JSON tool output, error codes and llms.txt for AI agents']}
 ])}) + `
<header class="top">${brand('./')}
<nav id="links" aria-label="Site"><a href="docs/">Guides</a><a href="#play">Examples</a><a href="docs/api/">API</a><a href="${repo}">GitHub</a></nav>
<a class="btn go" href="docs/starter/">Make a game</a>
<button class="menu" aria-label="Menu" aria-expanded="false" aria-controls="links">${icon('menu')}</button>
</header>
<main id="main">
<section id="worlds" class="hero" aria-label="A world drawn by RaySynapse">
<div class="landscape"><div class="depth">
${worlds.map(([id,,alt],i) => `<img data-id="${id}" class="back ${i?'':'shown enter'}" src="media/${id}${i?'-thumb':''}.webp" ${i?'data-':''}srcset="media/${id}-small.webp 960w, media/${id}.webp 1920w" sizes="(max-width: 580px) 100vw, (max-aspect-ratio: 1/1) 160vw, 100vw" width="1920" height="1080" fetchpriority="${i?'low':'high'}" alt="${alt}" aria-hidden="${!!i}">`).join('')}
</div></div>
<div class="pitch">
<h1 class="display">${rise(['A', 'renderer', 'for', 'real&#8209;time', '3D&nbsp;games.'])}</h1>
<p>RaySynapse is an open-source C++ renderer. Write your game once. Ship it to Windows, and to a link anyone can open.</p>
<div class="actions"><a class="btn go" href="docs/starter/">Make a game</a><a class="btn" href="docs/">Read the guides</a></div>
${install()}
</div>
<div class="scene">
<div class="selection" role="group" aria-label="Choose a world">
${worlds.map(([id,name],i)=>`<button aria-label="Show ${name}" aria-pressed="${!i}" class="thumb"><img src="media/${id}-thumb.webp" width="108" height="62" alt=""></button>`).join('')}
</div>
<p aria-live="polite"><strong id="name">${worlds[0][1]}</strong> A live scene. It adds its own shaders to the stock pipeline.</p>
<div class="actions">
<button id="enter" class="btn">${icon('cube')} Fly through it</button>
<button id="motion" class="circle" aria-label="Play scene preview" title="Play scene preview">${icon('play')}${icon('pause')}</button>
<button id="watch" class="link">Watch the reel</button>
</div></div>
</section>

<section class="screens" aria-labelledby="screens">
<div class="say" data-reveal><h2 id="screens" class="display">One game. Two screens.</h2>
<p>The same code and the same shaders make a Windows program and a web page. Players open the page. Nothing to install.</p>
<a class="more" href="docs/observatory/">See how Meridian is built</a></div>
<figure class="compare" style="--cut:50%">
<div class="pair" data-reveal="wipe"><img src="media/meridian-d3d12.png" width="1280" height="720" loading="lazy" alt="A small robot walks toward a domed observatory, drawn by Direct3D 12 on Windows">
<img class="over" src="media/meridian-webgpu.png" width="1280" height="720" loading="lazy" alt="The same frame drawn by WebGPU in a browser">
<span class="tag left">Windows, Direct3D 12</span><span class="tag right">Browser, WebGPU</span>
<span class="cut" aria-hidden="true"></span><span class="grip" aria-hidden="true"></span>
<input type="range" min="0" max="100" step="2" value="50" aria-label="Slide between the Windows frame and the browser frame"></div>
<figcaption data-reveal>Meridian uses only what every new game gets. Drag the line.</figcaption>
</figure>
</section>

<section class="draws" id="engine" aria-labelledby="draws">
<h2 id="draws" class="display" data-reveal>You keep the game. It draws the frame.</h2>
<p class="lede" data-reveal>Your loop, your physics, your art. Hand over a scene and a camera each frame.</p>
<dl>
${draws.map(([term,body,guide],i) => `<div data-reveal style="--i:${i}"><dt class="display"><a href="docs/${guide}/">${term}</a></dt><dd>${body}</dd></div>`).join('')}
</dl>
<a class="more" href="docs/features/" data-reveal>Every feature, with its cost and its limits</a>
</section>

<section class="strip" aria-label="Blue Meridian" data-reveal="wipe">
<a href="?world=meridian"><img src="media/meridian-small.webp" srcset="media/meridian-small.webp 960w, media/meridian.webp 1920w" sizes="100vw" width="1920" height="1080" loading="lazy" alt="Northern lights and a ringed planet above a glacial fjord">
<p>Blue Meridian. Drawn live in a browser tab. Fly through it.</p></a>
</section>

<section class="agents" id="agents" aria-labelledby="agent">
<div class="say" data-reveal><h2 id="agent" class="display">Made for agents.</h2>
<p>Say what you want to play. Claude Code, Codex or Cursor builds it, plays it, looks at the picture and fixes what is wrong.</p>
<ul>
<li>One command plays the game and takes pictures.</li>
<li>Every error names its fix. Dull pictures get a hint too.</li>
<li>Guides, ${recipes} recipes and the whole API, offline.</li>
</ul>
<div class="actions"><a class="btn" href="docs/agents/">Build with an agent</a><a class="more" href="llms.txt">llms.txt</a></div></div>
<figure class="term" aria-label="An agent checks a game on both players" data-reveal="type">
<pre><code><b><i>$ </i><span class="typed">./dev check --all --json</span></b>${[
  '{',
  '  <u>"ok"</u>: <em>true</em>,',
  '  <u>"players"</u>: {',
  '    <u>"windows"</u>: { <u>"frames"</u>: 60, <u>"medianMs"</u>: 1.42, <u>"problems"</u>: [] },',
  '    <u>"web"</u>:     { <u>"frames"</u>: 60, <u>"medianMs"</u>: 2.15, <u>"problems"</u>: [] }',
  '  },',
  '  <u>"comparison"</u>: { <u>"ok"</u>: <em>true</em>, <u>"percent"</u>: 0.0015 }',
  '}'].map((line, i) => `<span class="ln" style="--i:${i}">${line}</span>`).join('')}</code></pre>
<figcaption>One command builds both players, plays 60 frames in each and compares the pictures. Output shortened.</figcaption>
</figure>
</section>

<section class="play" id="play" aria-labelledby="plays">
<h2 id="plays" class="display" data-reveal>Play what it draws.</h2>
<p class="lede" data-reveal>Each picture is a real frame. Open one in your browser.</p>
<div class="frames">
${plays.map(([href,src,alt,name,line,kind],i) => `<a href="${href}" data-reveal="wipe" style="--i:${i%2}"><img src="${src}" loading="lazy" width="1280" height="720" alt="${alt}"><span><strong class="display">${name}</strong>${line} <em>${kind}</em></span><i aria-hidden="true">${icon('play')}</i></a>`).join('')}
</div>
<p class="also" data-reveal>More to open: <a href="starter/">the starter game</a>, <a href="district/">District</a>, <a href="particle-lab/">Particle Lab</a> and <a href="docs/examples/">every example</a>.</p>
</section>

<section class="start" aria-labelledby="begin">
<h2 id="begin" class="display" data-reveal>Three commands to a game you can play.</h2>
<div class="commands" data-reveal="lines">
<pre><code>${['./dev new ../my-game', 'cd ../my-game', './dev'].map((line, i) => `<span class="ln" style="--i:${i}">${line}</span>`).join('')}</code></pre>
<button class="copy" type="button" aria-label="Copy the three commands">${icon('copy')}<span aria-live="polite">Copy</span></button>
</div>
<p data-reveal>Run them in a copy of the repository. You need Node 24, Git and a C++ compiler. It is a developer preview, so the API can still change.</p>
<div class="actions" data-reveal><a class="btn go" href="docs/starter/">Follow the starter guide</a><a class="btn" href="${repo}">${icon('git')} GitHub</a><a class="more" href="${release}">Release v${version}</a></div>
</section>
</main>
${foot('./')}
<dialog id="film" aria-label="RaySynapse showcase reel"><button class="circle close" aria-label="Close reel">${icon('close')}</button><video controls playsinline preload="none" aria-label="A desert gate opens onto a black hole that pulls in the sand. Daylight falls on a golden orrery in a flooded cathedral. A whale leaps beneath an aurora. Then three games: Night Shift, Tidal Relay and Meridian. Instrumental music and sound effects."></video></dialog>
<dialog id="flight" aria-label="Explore a world">
<canvas tabindex="0" aria-label="World flight"></canvas>
<div class="flight-head"><div class="flight-id"><img src="mark.svg" width="24" alt=""><strong></strong><span>Live WebGPU</span></div>
<button class="circle close" aria-label="Leave world">${icon('close')}</button></div>
<div id="status" role="status"></div>
<div class="hud" hidden>
<div class="hints"><span id="hint"></span> <a href="docs/flights/" target="_blank" rel="noopener">Controls</a></div>
<div class="bar"><button aria-label="Pause animation" class="circle" id="pause">${icon('pause')}${icon('play')}</button>
<div class="track"><input type="range" min="0" max="18" step=".01" value="0" aria-label="Flight position in seconds">
<button id="moment" aria-label="Jump to the main event"><span></span></button></div>
<button class="circle" id="reset" aria-label="Restart flight" title="Restart (R)">${icon('reset')}</button>
<button class="btn go" id="fly">Fly freely</button>
<button class="circle" id="full" aria-label="Toggle fullscreen">${icon('expand')}</button>
</div></div>
<div class="touch" hidden><button data-key="KeyW" aria-label="Forward">↑</button><button data-key="KeyS" aria-label="Backward">↓</button></div>
</dialog><script type="module" src="home.mjs"></script></body></html>`;
}
