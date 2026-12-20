import {head, icon, brand, repo, release, version, worlds} from './layout.mjs';

export function home() {
 return head('RaySynapse — Open-source C++23 game renderer', './', 'home', 'Build a real-time 3D game for Windows and the browser from the same C++ code, assets and shaders. Try the MIT-licensed renderer in Night Shift.') + `
<header class="top">${brand('./')}
<nav id="links"><a href="#worlds">Worlds</a><a href="#engine">Renderer</a><a href="docs/">Docs</a><a href="${repo}">GitHub ${icon('external')}</a></nav>
<a class="btn get" href="${release}">Get the alpha ${icon('external')}</a>
<button class="menu" aria-label="Menu" aria-expanded="false" aria-controls="links">${icon('menu')}</button>
</header>
<main id="main">
<section class="start-game" aria-labelledby="product">
<div class="start-copy"><span class="micro">Windows D3D12 &nbsp; / &nbsp; Browser WebGPU</span>
<h1 id="product">RaySynapse</h1>
<p>RaySynapse is an MIT-licensed C++23 renderer for real-time games. You own the game loop and ship the same scene, code and Slang shaders to Windows Direct3D 12 and browser WebGPU. The starter includes an animated character, input, lighting and live saves.</p>
<p class="prereqs">From a current checkout with Node 24 and the platform tools installed</p>
<pre><code>./dev new ../my-game
cd ../my-game
./dev</code></pre>
<nav aria-label="Start here"><a class="btn orange" href="docs/starter/">Make a game ${icon('arrow')}</a>
<a href="docs/features/">Feature matrix</a><a href="docs/fit/">Is it right for you?</a><a href="docs/agents/">Use an AI agent</a></nav></div>
<figure><img src="media/meridian-webgpu.png" width="1280" height="720" alt="The player approaching the mountain observatory">
<figcaption>Meridian · WebGPU &nbsp; <a href="docs/observatory/">Compare the Windows capture ${icon('arrow')}</a></figcaption></figure>
</section>
<section id="worlds" aria-label="World showcase" class="hero">
<div class="landscape">
${worlds.map(([id,,alt],i) => `<img data-id="${id}" class="back ${i?'':'shown'}" src="media/${id}${i?'-thumb':''}.webp" ${i?'data-':''}srcset="media/${id}-small.webp 960w, media/${id}.webp 1920w" sizes="(max-width: 580px) 100vw, (max-aspect-ratio: 1/1) 160vw, 100vw" fetchpriority="${i?'low':'high'}" alt="${alt}" aria-hidden="${!!i}">`).join('')}
</div>
<div class="intro">
<a href="${release}" class="micro eyebrow"><span class="dot"></span>Open source <span>/</span> v${version}</a>
<h2 class="world-title">World flights</h2>
<p>A C++23 renderer for real-time 3D games. <br>Direct3D 12 on Windows. WebGPU in the browser.</p>
<div class="actions">
<a href="docs/" class="btn orange">Get started ${icon('arrow')}</a>
<button id="watch">${icon('play')} Watch reel <small>00:30</small></button>
</div></div>
<div class="rail">
<div class="selection" aria-label="Choose a world">
${worlds.map(([id,name],i)=>`<button aria-label="Show ${name}" aria-pressed="${!i}" class="thumb"><img src="media/${id}-thumb.webp" width="108" height="62" alt=""><span>0${i+1}</span></button>`).join('')}
</div>
<div class="scene">
<button id="motion" class="circle" aria-label="Play scene preview" title="Play scene preview">
<svg class="clock" viewBox="0 0 42 42" aria-hidden="true"><circle cx="21" cy="21" r="20" pathLength="1"></circle></svg>
${icon('play')}${icon('pause')}</button>
<div aria-live="polite">
<span class="micro"><i></i><span id="preview-label">Preview</span> &nbsp; / &nbsp; <span id="counter">01</span> — 03</span>
<h2 id="name">Heliopause</h2></div></div>
<div class="controls"><button id="enter" class="btn">${icon('cube')} Enter world</button>
<button class="circle" aria-label="Previous world" id="prev">${icon('prev')}</button><button class="circle" aria-label="Next world" id="next">${icon('next')}</button></div>
</div>
</section>
<section class="inside" id="engine">
<div class="split">
<div><div class="micro section-label">The renderer</div>
<h2>From a single frame<br>to a living world<span>.</span></h2></div>
<p>Start with the C++ render core. Add a device, load a scene and give it motion. Your application controls when to update the scene and submit each frame.</p>
</div>
<div class="feature">
<a href="viewer/" class="viewer">
<img src="media/viewer.webp" loading="lazy" alt="The rangefinder camera in the WebGPU model viewer">
<span class="btn">${icon('cube')} Open model viewer ${icon('arrow')}</span></a>
<div class="details"><div class="micro">Live example &nbsp; / &nbsp; WebGPU</div>
<h3>Bring your own model</h3>
<p>Orbit the camera, sweep the light across the lens or drop in your own GLB. The viewer reads your file locally.</p>
<a class="text-link" href="docs/viewer/">Viewer guide ${icon('arrow')}</a>
</div></div>
<div class="feature" id="games">
<a href="night-shift/?pipeline" class="viewer">
<img src="media/night-shift-salute.png" loading="lazy" alt="The clerk salutes in front of a departing train">
<span class="btn">${icon('play')} Play Night Shift ${icon('arrow')}</span></a>
<div class="details"><div class="micro">Playable game &nbsp; / &nbsp; WebGPU</div>
<h3>Catch the 23:07</h3>
<p>Find the brass key and clear the line. Press V to watch the clerk follow your footsteps from the counter camera.</p>
<a class="text-link" href="docs/night-shift/">Build a first-person game ${icon('arrow')}</a>
</div></div>
<div class="feature">
<a href="tidal-relay/" class="viewer">
<img src="media/tidal-relay.webp" loading="lazy" alt="A tug towing two lights through a turquoise reef">
<span class="btn">${icon('play')} Play Tidal Relay ${icon('arrow')}</span></a>
<div class="details"><div class="micro">Playable game &nbsp; / &nbsp; WebGPU</div>
<h3>Race the tide</h3>
<p>Tow stranded buoys to the lighthouse. A longer line scores more, but one manta can cut the whole thing loose.</p>
<a class="text-link" href="docs/orbit/">Build a top-down game ${icon('arrow')}</a>
</div></div>
<div class="feature" id="effects">
<a href="last-coal/?hearth&amp;scatter&amp;refraction&amp;water&amp;shore" class="viewer">
<img src="media/last-coal.webp" loading="lazy" alt="Flames and a riveted iron bowl reflected in water between the cobbles">
<span class="btn">${icon('play')} Light the fire ${icon('arrow')}</span></a>
<div class="details"><div class="micro">Live example &nbsp; / &nbsp; Experimental</div>
<h3>The Last Coal</h3>
<p>Watch the fire in the water. Send a gust across the bowl, cut the fuel and follow the last thread of smoke.</p>
<a class="text-link" href="docs/last-coal/">Fire and smoke tutorial ${icon('arrow')}</a>
</div></div>
<div class="actions"><a class="btn" href="particle-lab/">Open Particle Lab ${icon('arrow')}</a><a class="text-link" href="docs/particle-lab/">Connect particle nodes ${icon('arrow')}</a></div>
<div class="modules">
${[['render','Frame preparation','Turn a scene and camera into ordered draws.'],['device','Two graphics backends','Share scene data and Slang shaders across players.'],['world','Large worlds','Stream cells and place objects in local coordinates.']].map(([id,title,body])=>`<a href="docs/${id}/"><span class="micro">engine::${id} ${icon('arrow')}</span><h3>${title}</h3><p>${body}</p></a>`).join('')}
</div></section>
<section class="start">
<div class="micro section-label">MIT licensed</div><h2>Make your first frame<span>.</span></h2>
<div class="actions"><a class="btn orange" href="docs/tour/#build-your-first-frame">Build the example ${icon('arrow')}</a>
<a class="btn" href="${repo}">${icon('git')} View source</a></div>
</section>
</main>
<footer>${brand('./')}<a href="docs/flights/">How the worlds work</a><a href="docs/contributing/">Contribute</a><a href="docs/notices/">Credits</a><a href="${repo}/blob/main/LICENSE">MIT License</a></footer>
<dialog id="film" aria-label="RaySynapse showcase reel"><button class="circle close" aria-label="Close reel">${icon('close')}</button><video controls playsinline preload="none" aria-label="An eclipse sweeps over a desert gate. A golden orrery rises from a flooded cathedral. A luminous whale leaps beneath an aurora. Instrumental music and sound effects."></video></dialog>
<dialog id="flight" aria-label="Explore a world">
<canvas tabindex="0" aria-label="World flight"></canvas>
<div class="flight-head"><div class="flight-id"><img src="mark.svg" width="26" alt=""><strong></strong><span class="micro">Live WebGPU</span></div>
<button class="circle close" aria-label="Leave world">${icon('close')}</button></div>
<div id="status" role="status"></div>
<div class="hud" hidden>
<div class="hints"><span id="hint"></span> <a href="docs/flights/" target="_blank" rel="noopener">Controls ↗</a></div>
<div class="bar"><button aria-label="Pause animation" class="circle" id="pause">${icon('pause')}${icon('play')}</button>
<div class="track"><input type="range" min="0" max="18" step=".01" value="0" aria-label="Flight position in seconds">
<button id="moment" aria-label="Jump to the main event"><span></span></button></div>
<button class="circle" id="reset" aria-label="Restart flight" title="Restart (R)">${icon('reset')}</button>
<button class="btn orange" id="fly">Fly freely</button>
<button class="circle" id="full" aria-label="Toggle fullscreen">${icon('expand')}</button>
</div></div>
<div class="touch" hidden><button data-key="KeyW" aria-label="Forward">↑</button><button data-key="KeyS" aria-label="Backward">↓</button></div>
</dialog><script type="module" src="home.mjs"></script></body></html>`;
}
