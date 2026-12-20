# RaySynapse contributor guidance

## Browser rendering stays WebGPU-only

**Owner decision · 19 December 2026.** Use WebGPU for every browser player, example and starter. Do not add or propose a WebGL or WebGL 2 backend, compatibility layer or fallback. This also applies to the P1.3 adoption work. Improve reach through WebGPU capability checks, scalable quality settings and testing on real devices.

When WebGPU or an adapter is unavailable, explain what the player can do before downloading the game payload. Test both a working WebGPU device and the unavailable path. An unsupported browser that gets clear guidance is an expected result.

## Build once, run everywhere, scale up

**Owner decision · 20 December 2026.** One game build runs on Windows Direct3D 12 and in a WebGPU browser. "The same game" means the same code, content and settings give a complete, correct picture on both. It does not mean identical pixels or an identical feature list. The quality target is photorealistic, AAA-class rendering on capable hardware. Never hold a technique back because one backend or a weaker device cannot run it.

- **Keep a shared baseline.** Every game must be playable and look finished with techniques that run on both backends. The starter's defaults and everything a player needs to read the game (silhouettes, contact, light direction) belong to this baseline.
- **Add capability tiers above it.** A technique that needs ray tracing, mesh shaders, bindless resources, more bindings, more memory or a faster GPU may run on one backend or on capable adapters only. Prefer a version that runs on both when it reaches comparable quality. Do not weaken the better path to match the weaker one.
- **Fall back automatically.** The game asks for an effect once, with the same setting on every platform. The renderer checks the adapter's capabilities, not the platform's name, and picks the best supported technique. Where the enhanced technique is unavailable, the nearest shared technique draws. Never leave a missing surface or a black frame, and never make the game handle a refusal for hardware reasons. Report the active technique in the state that tools and the game can read. No fallback is silent.
- **Design the pair together.** Land an enhanced technique with its fallback. In its guide name both, what each needs, what each costs and what a player loses on the fallback. Keep lighting intent, exposure and colour close enough that one set of content works on both.
- **Test each path where it runs.** Check the enhanced path on capable hardware in motion. Check the fallback on both backends, and force it on capable hardware too. A change of device or quality during play must keep the last good frame. Cross-backend image limits apply between like techniques. Compare an enhanced tier with its own reference, not with its fallback.
- **State reach honestly.** The [feature matrix](docs/features.md) says where each full technique runs and what draws elsewhere.

This does not reopen the WebGPU-only decision. A browser fallback is always another WebGPU technique.

## What we are building

RaySynapse is a C++23 renderer for real-time 3D games. A team should be able to light an original scene, animate its characters and ship the same game code and shaders on Windows D3D12 and browser WebGPU, with richer techniques where the hardware allows. Keep the underlying library useful for applications with their own passes, simulations and offline tools. The game owns its loop, rules, input, physics and content.

**Judge quality in a moving game.** Look for readable silhouettes in changing light, stable fine detail while turning, contact between moving characters and the world, responsive controls and predictable frame cost. A showcase with custom passes can establish an art direction. Verify reusable quality on the stock path with unrelated content. Point contributors to [the rendering paths](docs/game-api.md), [the work order](docs/roadmap.md#work-order) and [the acceptance criteria](docs/qualification.md).

## Keep one way to start

- **Choose the caller first.** For a new game, begin at the [starter](examples/starter/README.md). For an existing loop, use Stage with Pipeline for changing scenes, Device for a submitted forward packet, or the render core for a custom encoder. Extend the existing entry point before adding a second wrapper or a new option. Keep setup separate from per-frame work.
- **Review a public call as a user.** Show the minimum includes, CMake targets, shader staging, caller-owned data and an observable result. State units, defaults, lifetime of every borrowed view, invalidation, update order and how failure is reported. Handle edits must reject stale or foreign objects. Name the affected asset or setting on input errors. Test one ordinary mistake and recovery, including whether the last good frame can still be drawn.
- **Make cost visible.** State what allocates, uploads, recompiles or synchronizes. Keep optional work off the default path. Document unsupported combinations in the [compatibility table](docs/game-api.md#which-features-work-together). Measure first use separately from steady play. A faster isolated pass does not excuse a hitch during an edit or a camera turn.
- **Maintain one contract.** The [module table](engine/README.md#choose-modules) owns target selection. Keep the [starter source](examples/starter/template/main.cpp) and owning guide in sync. For API changes run the smallest example from a separate CMake parent using only the engine directory. Update the table and test when a target changes. Avoid needless renames. Explain any migration and keep the old path working where possible.

## The README is the front page

**Owner decision · 20 December 2026.** [README.md](README.md) is for someone who has never seen RaySynapse. It shows what the renderer looks like, says what you get and leads to a running game. It is not a log, a manual or a place to announce work.

- **The outline is fixed.** A title block with badges and navigation, one hero image, then these sections in this order: Why RaySynapse, Quick start, Features, Gallery, Documentation, Platforms, Project status, Contributing, Licence. Do not add, rename, reorder or nest sections. A change to the outline is an owner decision. Make it together with [the README test](tools/readme.test.mjs) and say why.
- **New work goes in a guide.** Describe a feature in its guide under `docs/` or in its example's README and list it in the [feature matrix](docs/features.md). Edit the README only when a newcomer needs to know: a new platform, a changed first command, or a capability that fits one of the six feature rows as a few linked words. Never add release notes, measurements, dates, task IDs, test results, API snippets, option lists or troubleshooting.
- **Write for a first-time reader.** Use short sentences and plain words. Link every claim to the guide that proves it, and keep it consistent with the feature matrix. State limits plainly in Platforms and Project status.
- **Images are real frames.** Use only captures from a running player. Label examples that add custom passes or use experimental paths beside the image. Give every image alt text and link it to a live page where one exists. The test pins the image set. Replace a capture only with a better one of the same kind.
- **Keep it short.** The test limits the page, each section, the single code block and the badges, and checks every link and anchor. When a section is full, move detail into a guide. Do not raise a limit to make room.
- Run `node --test tools/readme.test.mjs` after any README edit.

## The site keeps one look and tracks nobody

**Owner decision · 20 December 2026.** [raysynapse.com](https://raysynapse.com/) is the landing page and the guides. It should feel simple and beautiful, show real frames and lead to a running game. Use `https://raysynapse.com/` in every link. Never write the old `github.io` address in new text.

- **The landing page outline is fixed.** One live render with the headline, then these sections in this order: One game. Two screens. You keep the game. It draws the frame. Made for agents. Play what it draws. Three commands to a game you can play. Then the shared footer. Do not add, rename or reorder sections. A change to the outline is an owner decision. Make it together with [the site test](website/site.test.mjs) and say why.
- **Few words, plain words.** Write short sentences a newcomer understands. Name what a player or a developer gets, not how it is built. The test limits the word count. When a section is full, link to a guide. Never add release notes, measurements, dates, task IDs, option lists or a second call to action per section.
- **The agent promise stays true.** The landing page says the project is made for agents. Keep [the agent guide](docs/agents.md), `llms.txt`, the JSON answers and the recipes working in the same change that touches them. Show real output only.
- **Images are real frames.** Use only captures or live scenes from a running player. Say beside the picture when a scene adds its own shaders or uses an experimental path.
- **One look.** Colours, type and spacing live in [base.css](website/static/base.css). The landing page and the guides share them, with the same header mark and footer. Do not add a second accent colour, another typeface, a card grid, a gradient or scroll animation. Check a change at desktop and phone width, in the light and the dark setting of the guides.
- **No tracking.** No cookies, no analytics, no advertising and nothing loaded from another server: no remote font, script, badge, picture or embed. Serve every file from the site. The test scans every built page. [The privacy page](website/guides/privacy.md) must stay true. If a page starts to store or send anything, change the page and the privacy text together, or do not ship it.
- **Easy to find, for people and for agents.** The landing page says what RaySynapse is in its first sentence. Every page has one `h1`, its own title, a true description of at most 160 characters, a canonical `https://raysynapse.com/` address and structured data that says only what the page says. The build writes `sitemap.xml`, `robots.txt`, `llms.txt`, `llms-full.txt` and a Markdown copy of every guide. Never close the site to a search engine or an assistant. Give every picture alt text and its size. Never add words, pages or hidden text only for a search engine.
- Run `node website/build.mjs` and `node --test website/site.test.mjs` after any change to the site.

## Guides have one shape

**Owner decision · 20 December 2026.** The guides are for someone making a game. Each page says what you get, how to turn it on, what it costs and where it stops. Everything else belongs in the engineering record.

- **One map.** The table in [docs.mjs](website/docs.mjs) is the only navigation. Its groups are fixed in this order: Start, Features, Reference, Examples, Project. Sections inside Features are Light, Image, Materials, Characters, Worlds, Effects and Game kit. A new group or section is an owner decision. Every row has a short title and one plain line that says what the reader gets. A page's address never changes.
- **Add a page only for something a reader can use.** A feature a game can turn on gets one feature guide, one row in the [feature matrix](docs/features.md) and one row in the map, in the same change. A new option, tier or fallback of an existing feature extends that feature's guide. A new example gets its README under Examples. Never add a page for a task, an experiment, a review, a plan or a measurement.
- **A feature guide has five parts, in this order.** What you get, in one or two plain sentences. Turn it on, with the lines to change. What it costs. Limits, with what draws instead on the fallback. What to do when it fails. Use the feature's everyday name in the title. Explain a term once or link the [glossary](docs/glossary.md).
- **Keep the evidence out of the guide.** Measured numbers, dates, hardware lists, task IDs, trial history, failed approaches and review notes go in the [test log](docs/progress.md) or under `docs/engineering/`. The guide states the conclusion in one sentence and links the record. Records are built and searchable but stay out of the sidebar. List a new record in the `Engineering record` rows.
- **Edit before you add.** When you touch a guide, remove what a game developer does not need: history, internal names, repeated warnings, a second explanation of the same step. A guide that grows past what its five parts need is split by feature, never by date or by phase.
- **The API reference is generated.** `node tools/digest.mjs` writes [docs/api](docs/api/index.md) from the public headers. Never edit those pages by hand. Document a function in its header comment. A new module gets a row in the map. Every [recipe](docs/recipes/index.md) compiles and becomes a page by itself.
- **Agents read the same pages.** Every guide has a Markdown copy and an entry in `llms.txt`. Keep [the llms test](website/llms.test.mjs) green.
- Run `node website/build.mjs`, `node --test website/site.test.mjs website/llms.test.mjs tools/manual.test.mjs` after any change to a guide or the map.

## One version, one release

**Owner decision · 20 December 2026.** A release is one version, one annotated `v<version>` tag and one release page. The renderer, the web viewer, the source archive, the C++ SDK, its vcpkg port and its Conan recipe all carry that version. Do not add a second version line, tag prefix or release page for a package, a language binding or a tool.

- **Three channels on that one line.** A version is an alpha, a beta or stable, as [the release guide](docs/releases.md#channels) defines them: `0.2.0-alpha.3`, then `0.2.0-beta.1`, then `0.2.0`. A channel never gets its own tag prefix, page or package name. Moving up a channel is an owner decision.
- **Follow the one checklist.** [Maintain a release](docs/releases.md#maintain-a-release) is the only procedure. `node packaging/release.mjs` makes every file from the release commit and [names.mjs](packaging/names.mjs) fixes the tag and file names. Add a new channel to that script and that checklist. Never write a second procedure.
- **Release only when the owner asks.** Tag the exact tested commit, wait for tag CI and attach every file in one step. Push `main` after the published downloads are verified.
- **Test before publishing.** CI installs the SDK archive of every commit with vcpkg and Conan, so keep that job green between releases. Run `node packaging/candidate.mjs` on Windows before the tag exists. The workflow that runs when the release reaches `main` confirms the downloads. It is not the first test.
- **Published means frozen.** Never replace a file, move a tag or change a published registry entry. Ship a correction as a new version. A fix to packaging alone uses the package manager's own revision.
- **Keep every version checked.** [The release test](website/release.test.mjs) compares each version string, download link and registry entry. Add a new place to it in the same change.

## Prioritize playable games

Start with [what works and the work order](docs/roadmap.md#building-a-game), then read the relevant [result](docs/progress.md). Pick one task a developer or player will be able to do. Name the affected project, public entry point and the smallest test that will decide it. Prefer fixing a broken game workflow, missing content, obvious defects in normal play or a repeatable frame budget miss over polishing a single close-up. Reuse existing scenes.

- **Get it into a player early.** Keep a working fallback. Show the change in ordinary motion, check its cost and exercise the off path. Use the existing controls and focused regression tests to fix a visible defect or close a documented qualification gap each cycle. Do not start new diagnostic tools or inspector modes. Stop when the result changes the decision.
- **Stop a stalled approach.** After two failed variations on the same defect, or at the first checkpoint with no new decision, stop tuning. Count attempts across agents and sessions. Check the earliest divergence, the reference and an actual implementation. Do not restart the same sweep with more samples, a new weight or a different scene.
- **Move on in the same session.** As soon as an issue proves narrow, save one [parked entry](docs/roadmap.md#parked-issues) with scope, evidence, workaround and a concrete reason to reopen. Put numbers, repro and failed approaches in the test log. Within the assigned scope, take the next independent task in the work order. Elapsed time or a new session alone never reopens an issue. For crashes, data loss, missing geometry, unsafe fallback or a serious gameplay regression, protect users first. Disable or revert the affected change, keep the blocker visible and change approach or get a focused review.
- **Delegate outcomes.** Give each agent a distinct path, test, stop condition and handoff. Check the implementation, reproduce the deciding result and redirect stalled work. Reuse matching evidence by revision and inputs. Do not schedule duplicate benchmarks or overlapping GPU measurements.
- **Report game use and qualification separately.** Say what changed in a player, how to try it, remaining limits and the next decision. Reserve the full matrix for a viable candidate or a release. Keep the [production gates](docs/qualification.md) intact. A parked failure still blocks the claim it contradicts.

## The renderer boundary is mandatory

RaySynapse renders content supplied by the caller. A new scene, model, material style or effect must be possible without changing the engine. A new project starts with an empty scene. Keep `engine/` independently buildable and generic.

- **Renderer primitives** include buffers and draws, mesh and image import, material and light descriptions, transforms, cameras, simulation and sampling kernels, sorting, compositing and explicit extension points. Accept caller data. Choose neutral defaults, state units and limits and reject invalid inputs before submission.
- **Hosts own authored content.** Put meshes, textures, animation clips, sound, effect recipes, procedural asset generators, object placement, named presets, artistic curves, camera paths and project-specific shaders under `examples/<name>/` or in the consuming application. Do not copy them into the library, bake them into initializers, hide them behind a flag or rename a fixed recipe to sound generic. Never have the renderer reach back into an example at build or run time.
- **Keep tests separate.** A minimal synthetic fixture for a numerical or import test may live with that test. The existing opt-in diagnostic studio is a test host. Keep its fixtures out of runtime targets and default scenes. New showcases go in `examples/`. No packaged art or audio under `engine/`.
- **Review every change across the boundary.** Identify what the caller supplies, where it is validated and what is reusable with unrelated inputs. Exercise at least two materially different inputs and a disabled or empty case. Build the public API from a clean parent with only `engine/`. Reject changes that need a scene name, asset path, hardcoded shape count, palette, timing, emitter behavior or object ID to work. A documented hardware or storage limit must be independent of an example.
- **Teach the primitive first.** Make the first public snippet use caller-owned data. Distinguish simulation from drawing. Link to the host’s source for a complete effect. For a breaking change include the replacement calls and affected versions. Check headers, shaders, bindings, build targets, exports, tests and published examples together.
- Run `node --test tools/boundary.test.mjs`, `make check`, `pnpm lint` and the relevant host checks. The [boundary check](tools/boundary.test.mjs) catches known leaks. Review semantics as well. If a new leak is found, remove it and add a failing example to the check.

## Contribution checks

Use **adoption P1.1** for the game workflow and **rendering P1.1** for colour, for example. Always qualify overlapping IDs in reviews and handoffs. A local experiment, an example passing and a production phase passing are different claims.

Run `make start` for the menu, or `./dev list` (`dev.cmd list` on Windows) in a script to find the runnable tasks. Players are declared once in [dev.mjs](tools/dev.mjs). Add `--dry-run` to a task to print its commands without running them. See [developer commands](docs/dev.md).

- Read [CONTRIBUTING.md](CONTRIBUTING.md) and the affected module guide. Keep the render core usable with GLM alone. Put application-specific logic in an example or host.
- With every feature or behavior change, update its public guide, example and tests in the same change. Explain how to try it, what to expect, limits and recovery. Follow [Guides have one shape](#guides-have-one-shape). Update the [first steps](website/guides/start.md) and [the map](website/docs.mjs) when entry points change.
- Run `make check` for the portable suite and `make site` for the generated guides and flights. See [site development](website/README.md) for tools. Verify changed rendering paths on hardware, including motion. Identify custom shaders and experimental paths. Keep generated art separate from real player captures.
- Keep the [roadmap](docs/roadmap.md) and [test log](docs/progress.md) in sync. For a renderer algorithm, review primary research and shipped implementations before choosing alternatives. Freeze the [comparison and budgets](docs/qualification.md) before tuning. Deliver a hands-on example, a recovery path and explicit supported settings. Inspect real motion and measure both hardware backends. For a tiered technique measure the enhanced path and its fallback. Preserve failed trials and original thresholds. Every interactive test scene supports backtick to enter free flight and return to the previous camera.
- Document new dependencies and assets in [NOTICES.md](NOTICES.md). Keep build output under `out/`. Commit only intended, reviewed web media. Never bundle private project content or credentials.
