import metadata from '../package.json' with {type: 'json'};
export const repo = metadata.repository.replace(/^github:/, 'https://github.com/');
export const version = metadata.version;
export const release = repo + '/releases/tag/v' + version;
export const site = metadata.homepage;
export const worlds = [
  ['choir', 'The Drowned Choir', 'A shaft of daylight in a flooded cathedral with stained-glass windows', 'Stone, water and light'],
  ['heliopause', 'Heliopause', 'A machine gate over red dunes at sunset', 'Dunes, metal and dust'],
  ['meridian', 'Blue Meridian', 'Northern lights and a ringed planet above a glacial fjord', 'Ice, aurora and stars']
];
// Scenes the front page can open by their address but does not show.
export const guests = [['flats', 'Salt Flats']];

const strokes = {
  arrow: 'M4 12h16m-7-7 7 7-7 7',
  external: 'M5 19 19 5M6 5h13v13',
  play: 'M6 4v16l13-8Z',
  pause: 'M8 5v14m8-14v14',
  next: 'm9 5 7 7-7 7',
  prev: 'm15 5-7 7 7 7',
  close: 'M5 5l14 14M5 19 19 5',
  menu: 'M3 8h18M3 16h18',
  book: 'M2 5q5-2 10 1 5-3 10-1v15q-5-2-10 1-5-3-10-1ZM12 6v15',
  down: 'M12 3v17m-7-7 7 7 7-7',
  cube: 'm12 2 9 5v10l-9 5-9-5V7Zm9 5-9 5-9-5m9 5v10',
  cross: 'M12 1v5m0 12v5M1 12h5m12 0h5M4 12a8 8 0 1 0 16 0 8 8 0 1 0-16 0Z',
  expand: 'M9 3H3v6m12-6h6v6M3 15v6h6m12-6v6h-6',
  search: 'm16 16 5 5M3 10.5a7.5 7.5 0 1 0 15 0 7.5 7.5 0 1 0-15 0Z',
  copy: 'M9 9h12v12H9zM5 15H3V3h12v2',
  reset: 'M3 11a9 9 0 1 1 2 7M3 4v7h7',
  git: 'M9 21v-3c0-1 .4-1.6 1-2-4-.4-7-2-7-7a6 6 0 0 1 2-4q-.6-2 0-3 2 0 4 1a13 13 0 0 1 6 0q2-1 4-1 .6 1 0 3a6 6 0 0 1 2 4c0 5-3 6.6-7 7 .6.4 1 1 1 2v3M9 19q-4 1-5-2l-2-1'
};
export const icon = key => `<svg aria-hidden="true" viewBox="0 0 24 24" fill="${key === 'play' ? 'currentColor' : 'none'}" stroke="currentColor" stroke-width="${key === 'pause' ? '3' : '1.8'}" stroke-linecap="round" stroke-linejoin="round"><path d="${strokes[key]}"/></svg>`;
export const brand = root => `<a class="brand" href="${root}" aria-label="RaySynapse home"><img width="26" height="26" src="${root}mark.svg" alt="">RaySynapse</a>`;
// One footer for the landing page and every guide.
export const foot = root => `<footer class="foot"><div>${brand(root)}<p>An open-source renderer for real-time 3D games. MIT licensed.</p><p class="by">Made by <a href="https://x.com/georgevibing" rel="me noopener">georgevibing<svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true"><path d="M18.244 2.25h3.308l-7.227 8.26 8.502 11.24H16.17l-5.214-6.817L4.99 21.75H1.68l7.73-8.835L1.254 2.25H8.08l4.713 6.231zm-1.161 17.52h1.833L7.084 4.126H5.117z"/></svg></a></p></div>
<div><h2>Use it</h2><a href="${root}docs/starter/">Make a game</a><a href="${root}docs/">Guides</a><a href="${root}docs/api/">API reference</a><a href="${root}docs/agents/">Build with an agent</a></div>
<div><h2>See it</h2><a href="${root}docs/examples/">Games and examples</a><a href="${root}viewer/">Model viewer</a><a href="${root}docs/features/">All features</a></div>
<div><h2>Project</h2><a href="${repo}">GitHub</a><a href="${release}">Release v${version}</a><a href="${root}docs/privacy/">Privacy</a><a href="${root}docs/notices/">Credits</a></div></footer>`;
const attribute = value => value.replaceAll('&', '&amp;').replaceAll('"', '&quot;').replaceAll('<', '&lt;');
// Structured data for search engines and assistants. It may only say what the page itself says.
export const data = graph => `<script type="application/ld+json">${JSON.stringify({'@context': 'https://schema.org', '@graph': graph}).replaceAll('<', '\\u003c')}</script>`;
// page.path is the page's address under the site. page.extra is more markup for the head.
export function head(title, root, css, description, page = {}) {
 const desc = attribute(description), name = attribute(title), url = site + (page.path ?? '');
 return `<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1, viewport-fit=cover">
<title>${title.replaceAll('&', '&amp;').replaceAll('<', '&lt;')}</title><meta name="description" content="${desc}">
<meta name="robots" content="${page.hidden ? 'noindex' : 'index,follow,max-image-preview:large'}">${page.hidden ? '' : `<link rel="canonical" href="${url}">`}
<meta name="theme-color" content="#000000" media="(prefers-color-scheme: dark)"><meta name="theme-color" content="#ffffff" media="(prefers-color-scheme: light)"><meta property="og:type" content="${page.article ? 'article' : 'website'}">
<meta property="og:site_name" content="RaySynapse"><meta property="og:url" content="${url}">
<meta property="og:title" content="${name}"><meta property="og:description" content="${desc}">
<meta property="og:image" content="${site}media/share.jpg"><meta property="og:image:width" content="1440"><meta property="og:image:height" content="810">
<meta property="og:image:alt" content="RaySynapse. Open source, C++23, Direct3D 12 and WebGPU. A ring-shaped gate stands above dunes at sunset.">
<meta name="twitter:card" content="summary_large_image"><meta name="twitter:title" content="${name}"><meta name="twitter:description" content="${desc}"><meta name="twitter:image" content="${site}media/share.jpg">
${page.extra ?? ''}<link rel="icon" href="${root}mark.svg" type="image/svg+xml">
<link rel="preload" href="${root}bricolage.woff2" as="font" type="font/woff2" crossorigin>
<link rel="stylesheet" href="${root}base.css"><link rel="stylesheet" href="${root}${css}.css">
</head><body><a class="skip" href="#main">Skip to content</a>`;
}
