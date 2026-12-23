You are working on RaySynapse on a MacBook Air (M5). The job: three fixes to the light that bounces between surfaces, plus one quick timing. No AI goes into the renderer.

## Find everything

1. In the RaySynapse checkout, fetch and start from the newest `origin/main` (7b10544 or later) in your own worktree. Read `AGENTS.md` first and follow it.
2. This folder is the branch `light-fixes-kit`. It shares no history with main. Check it out beside the checkout with `git worktree add --detach ../light-fixes-kit origin/light-fixes-kit`. Never merge it, and copy nothing from it into main or your own branch. It holds:
   - `faults.png`: the faults in the real renderer. Columns: the simulator's probes, the renderer's probes, traced contact twice, the exact answer.
   - `scenes/*.glb` and `scenes.json`: six test rooms with their sky and sun values.
   - `exact/*.f32`: the exact light for views 1 and 2 of each.
   - `compare.mjs`: gives one error number for a frame. How to make the frame is at the top of the file.
   - `test-game-main.cpp` and `test-game.json`: the small test game used on Windows, made from `examples/light-room`. Copy the light room to a folder outside the checkout, use this `main.cpp`, and put the scenes in `levels/`. It is driven by environment variables (RS_VIEW, RS_MODE, RS_CHANNEL, RS_SKY, RS_SUN, RS_POWER). A browser has none, so pass the same values another way, such as the page address.
   - `sim/sim.py`: the simulator. It needs an NVIDIA card, so only read it. The fix for job 1 is in `relight(..., once=True)`.
   - `light-n16.html`: the timing page.
3. The code to change:
   - `engine/device/shaders/ambient-occlusion.slang`: traced contact, near the comment "A nearby surface replaces the light that the probes saw from its direction".
   - `engine/device/shaders/diffuse-grid.slang`: `fieldLight`, how a surface reads the probes.
   - `engine/device/shaders/light-points.slang` and `points.slang`: light points, one per 4x4 pixels.
   - Guides: `docs/ambient-occlusion.md`, `docs/indirect-light.md`.

## Job 0: timing, five minutes

Close other heavy programs, open `light-n16.html` in Chrome, wait for the numbers, reload twice. Tell me the median and 95% times. The limit is 2 ms. Do nothing else with it.

## Before you change anything

Draw the six scenes with probes alone and with traced contact, and run `compare.mjs`. On Windows D3D12, view 1 gave:

| Scene | Probes | Traced contact |
|---|---|---|
| s1012, yard | .034 | .131 |
| s1024, yard | .038 | .086 |
| s1003, dim flat | .205 | .174 |
| s1007, dim room | .627 | .547 |

If yours are far off, fix the setup first. Also time traced contact in the light room and District at 1080p.

## Job 1: traced contact is too dark in the open

Likely cause: a short ray that misses returns the probes' average light, which already includes the dark ground. A ray that hits the ground then darkens the surface a second time.
Fix to try: on a hit, start from the average light, take out only what the probes had from that ray's direction (mean + 1.5 * dot(slope, direction), without the lamps, plus the open sky in that direction), and add what the hit surface really sends. Same rays.
Done when:
- Traced contact adds at least 50% less error over probes than today, summed over s1011 views 1 and 2, s1012 view 1, s1018 view 2 and s1024 view 1. The simulator removed about 63%.
- The light room is no worse, and s1003 is at most .015 worse. That dim flat is the weak spot.

## Job 2: traced contact at light points

Today `traced` looks at every pixel, even where other light uses light points. Trace once per light point and smooth over neighbours with the existing 5x5 step. In the simulator this matched every pixel within about .01, with about 16 times fewer rays. That has never been tried in the real renderer.
Done when:
- The error is within .01 of every pixel in all six scenes and the light room.
- It is faster on this Mac, measured in alternating runs.
- It flickers no more than today, in a still view and in a moving one.
- `LightPoints::everyPixel` still gives the old way.

## Job 3: light leaks along room corners

See s1007 view 1: bright lines where walls and ceiling meet. It happens with probes alone, on Windows, and in the simulator, so the shared method is wrong, not one backend. The cause is not known. Find it before you change anything: look at which probes light those pixels, and why they count as visible.
Done when the lines are gone at normal zoom, the error in s1007 is lower, and the light room and the other scenes are no worse.

## Rules

- Do the jobs in this order, one commit each. After two failed tries on the same fault, park it with what you learned and go on.
- Never loosen a test or change a limit after seeing a result.
- WebGPU only in the browser. The same shaders must keep working on D3D12.
- Another session is changing `lobes.slang`, `transport.slang`, both `transport.cpp` and `engine/render/lobes.hpp` on the PC. If you need one of those, keep the change small and rebase often.
- Run the kit-check image tests for indirect light, occlusion and shade on WebGPU, plus `make check` and `pnpm lint`. Occlusion already has 11 known, parked failures: no new ones.
- Update the guides, the roadmap and the test log. Use only public examples as evidence there (light room, starter, District, kit-check), and don't mention these test scenes or the AI experiment.
- Commit as `georgevibing <289208279+georgevibing@users.noreply.github.com>`. Use no other name or email.
- You can't test D3D12 on the Mac. Push to a branch named `bounce-light-fixes`, not to main. The session on the PC checks D3D12 and then puts it on main.

## Report back

Short and in plain words: the timing from job 0; for each job fixed, parked or not started, with error before and after; milliseconds before and after on this Mac; a before and after picture; the branch and its last commit.
