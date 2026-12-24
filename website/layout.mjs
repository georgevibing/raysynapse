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
// Scenes that open by their address. The first screen does not show them.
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
// Logos of languages and package managers, each in the colour of the text around it. Sources are in NOTICES.md.
const logos = {
  typescript: [24, 'M1.125 0C.502 0 0 .502 0 1.125v21.75C0 23.498.502 24 1.125 24h21.75c.623 0 1.125-.502 1.125-1.125V1.125C24 .502 23.498 0 22.875 0zm17.363 9.75c.612 0 1.154.037 1.627.111a6.38 6.38 0 0 1 1.306.34v2.458a3.95 3.95 0 0 0-.643-.361 5.093 5.093 0 0 0-.717-.26 5.453 5.453 0 0 0-1.426-.2c-.3 0-.573.028-.819.086a2.1 2.1 0 0 0-.623.242c-.17.104-.3.229-.393.374a.888.888 0 0 0-.14.49c0 .196.053.373.156.529.104.156.252.304.443.444s.423.276.696.41c.273.135.582.274.926.416.47.197.892.407 1.266.628.374.222.695.473.963.753.268.279.472.598.614.957.142.359.214.776.214 1.253 0 .657-.125 1.21-.373 1.656a3.033 3.033 0 0 1-1.012 1.085 4.38 4.38 0 0 1-1.487.596c-.566.12-1.163.18-1.79.18a9.916 9.916 0 0 1-1.84-.164 5.544 5.544 0 0 1-1.512-.493v-2.63a5.033 5.033 0 0 0 3.237 1.2c.333 0 .624-.03.872-.09.249-.06.456-.144.623-.25.166-.108.29-.234.373-.38a1.023 1.023 0 0 0-.074-1.089 2.12 2.12 0 0 0-.537-.5 5.597 5.597 0 0 0-.807-.444 27.72 27.72 0 0 0-1.007-.436c-.918-.383-1.602-.852-2.053-1.405-.45-.553-.676-1.222-.676-2.005 0-.614.123-1.141.369-1.582.246-.441.58-.804 1.004-1.089a4.494 4.494 0 0 1 1.47-.629 7.536 7.536 0 0 1 1.77-.201zm-15.113.188h9.563v2.166H9.506v9.646H6.789v-9.646H3.375z'],
  cplusplus: [24, 'M22.394 6c-.167-.29-.398-.543-.652-.69L12.926.22c-.509-.294-1.34-.294-1.848 0L2.26 5.31c-.508.293-.923 1.013-.923 1.6v10.18c0 .294.104.62.271.91.167.29.398.543.652.69l8.816 5.09c.508.293 1.34.293 1.848 0l8.816-5.09c.254-.147.485-.4.652-.69.167-.29.27-.616.27-.91V6.91c.003-.294-.1-.62-.268-.91zM12 19.11c-3.92 0-7.109-3.19-7.109-7.11 0-3.92 3.19-7.11 7.11-7.11a7.133 7.133 0 016.156 3.553l-3.076 1.78a3.567 3.567 0 00-3.08-1.78A3.56 3.56 0 008.444 12 3.56 3.56 0 0012 15.555a3.57 3.57 0 003.08-1.778l3.078 1.78A7.135 7.135 0 0112 19.11zm7.11-6.715h-.79v.79h-.79v-.79h-.79v-.79h.79v-.79h.79v.79h.79zm2.962 0h-.79v.79h-.79v-.79h-.79v-.79h.79v-.79h.79v.79h.79z'],
  npm: [24, 'M1.763 0C.786 0 0 .786 0 1.763v20.474C0 23.214.786 24 1.763 24h20.474c.977 0 1.763-.786 1.763-1.763V1.763C24 .786 23.214 0 22.237 0zM5.13 5.323l13.837.019-.009 13.836h-3.464l.01-10.382h-3.456L12.04 19.17H5.113z'],
  vcpkg: [16, 'M7.26327 5.04812C3.93898 3.87134 1.56219 5.37015 0.185093 7.09556C0.1329 7.15917 0.0325286 7.11942 0.0445732 7.03593C0.12487 6.57873 0.313569 5.68422 0.682935 4.86525C2.18449 1.53766 6.17926 -0.0804157 8.55605 0.00307216C10.9328 0.08656 13.7794 1.64102 12.7917 3.83556C11.9205 5.77566 10.7401 6.28056 7.26327 5.04812ZM4.7781 4.99633C4.7781 4.9526 4.74598 4.91284 4.69781 4.91284C3.59372 4.94067 1.24504 5.67218 0.0285373 7.88262C0.0245224 7.89057 0.0205071 7.89853 0.0205071 7.91045C-0.356889 10.5542 4.59743 12.2796 4.7781 4.99633ZM8.73671 10.9519C12.061 12.1286 14.4378 10.6298 15.8149 8.90443C15.8671 8.84082 15.9675 8.88057 15.9554 8.96406C15.8751 9.42126 15.6864 10.3158 15.3171 11.1347C13.8195 14.4623 9.82474 16.0804 7.44795 15.9969C5.07116 15.9134 2.22463 14.359 3.21228 12.1644C4.07949 10.2283 5.26387 9.7234 8.73671 10.9519ZM11.2139 11.0433C11.2139 11.087 11.246 11.1268 11.2942 11.1268C12.3982 11.099 14.755 10.3317 15.9715 8.11727C15.9755 8.10931 15.9795 8.10136 15.9795 8.08944C16.3569 5.44963 11.3945 3.76 11.2139 11.0433Z'],
  conan: [24, 'M11.709 0 0 5.534V16.76L11.984 24l4.857-2.706V9.998c.13-.084.275-.196.399-.27l.032-.017c.197-.11.329-.102.23.33v10.884l6.466-3.603V6.11L24 6.093Zm.915 2.83c.932.02 1.855.191 2.706.552 1.32.533 2.522 1.364 3.45 2.429a62.814 62.814 0 0 1-3.044 1.616c.56-.853.14-2.009-.76-2.455-.93-.648-2.093-.73-3.205-.674-1.064.175-2.258.51-2.893 1.474-.722.862-.084 2.11.914 2.408 1.2.509 2.543.38 3.806.413-.975.457-1.931.97-2.927 1.358-1.701-.176-3.585-.917-4.374-2.51-.574-1.178.215-2.572 1.319-3.14a11.426 11.426 0 0 1 3.336-1.348 9.212 9.212 0 0 1 1.672-.123Z']
};
export const logo = key => `<svg aria-hidden="true" viewBox="0 0 ${logos[key][0]} ${logos[key][0]}" fill="currentColor"><path d="${logos[key][1]}"/></svg>`;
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
