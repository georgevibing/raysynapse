# Presets on a MacBook Air

22 December 2026 · MacBook Air, Apple M5 with a 10-core GPU, 32 GB, macOS 26.6, mains power, 60 Hz display of 1470 × 956 points at 2× · Chromium 160.0.8195.19 from Playwright, WebGPU over Metal

## 1. Verdict

**Presets · on by default**

**Body shade · fits at neither Medium nor High in District.** Medium misses narrowly. See part 9, added after `f5e0672`.

## 2. Ready for shadows

**yes.** The soft filter is cheaper since `f5e0672`. Time left below 16.7 ms there, on the same cautious reading, walk / turn / busiest view:

| At `f5e0672` | Medium | High |
|---|---|---|
| Starter | 7.2 / 9.3 / 3.5 | −3.2 / 1.7 / −12.9 |
| District | 0.9 / 2.7 / −7.4 | −10.9 / −8.9 / −20.2 |

**District still has only about 1 ms on the walk at Medium, or 2 ms as measured at 60 Hz.** Part 9 has the details. The rest of this part is the state at `620231d`, before `77dc1a3` widened the soft edge.

**At `620231d`.** The starter has 6.6 ms left at Medium on the walk and 3.9 ms in its busiest view. **District has almost nothing left at Medium (0.1 ms on the walk), and High has nothing left on this machine.**

GPU time left below 16.7 ms on the final presets, warm. **This is the cautious reading.** It comes from runs without the display's limit, where the same work takes about a quarter longer than in a loaded frame at 60 Hz. District's walk at Medium takes 14.3 to 14.5 ms at 60 Hz, so about 2 ms are left there in play. Plan with the numbers in the table:

| Walk / turn / busiest view | Medium | High |
|---|---|---|
| Starter | 6.6 / 9.1 / 3.9 | −3.8 / 1.3 / −12.3 |
| District | 0.1 / 1.4 / −9.2 | −12.0 / −9.2 / −21.1 |

Every negative cell is a view with more than 5% late frames at 60 Hz, and no other cell is. Sun shadows already take a third of the starter's Medium frame and half of District's, nearly all of it in shading and not in the depth passes. The compact filter saves most of that in the starter. If you need room in District before that, `gpu::TemporalScale::percent67` in its Medium row frees about 6 ms and costs picture. See parts 6 and 7.

## 3. What each preset draws now

| Preset | Before | Now |
|---|---|---|
| Starter Low | Plain temporal filter, one 512² sun map | The same picture, byte for byte |
| Starter Medium | Plain temporal filter | Every pixel drawn and detail rebuilt from earlier frames, `Scale::native` with `History::output` |
| Starter High | Plain temporal filter. Reflections since `8b86b54` | `Scale::native` with `History::automatic`, and the reflections |
| District Low | Two thirds of each side, plain enlargement | The same |
| District Medium | Two thirds of each side, plain enlargement | Every pixel drawn and detail rebuilt, `native` with `output` |
| District High | Plain temporal filter | `native` with `automatic`. Reflections only with `?district=wet`, as before |

The brief's first candidate for Medium was 67%. It lost to the old Medium in both games, so Medium is `native` with the smaller history, the brief's second choice. In District it beats the old Medium on every row of the picture test. In the yard it is a trade: 19 to 51% fewer jumping pixels, but edges a little softer than before, 89 to 91% of the reference's contrast against 93 to 95%. It holds 60 on the walk and the turn, and **with the crowd of 120 robots it is slower than before**: 33 ms with 67% late frames, against 16.7 ms with 16%. Auto goes to Low there. A player who sets Medium by hand does not get that help.

Straight after ten minutes of play, in Chromium. Each cell is median frame ms / frames over 25 ms / median GPU ms. Before is `74451af`.

| Preset | Build | Walk | Turn | Busiest view |
|---|---|---|---|---|
| Starter Low | Before | 16.7 / 0.0% / 4.5 | 16.7 / 0.0% / 5.0 | 16.7 / 0.0% / 12.2 |
| Starter Low | Now | 16.7 / 0.0% / 4.5 | 16.7 / 0.0% / 5.1 | 16.7 / 0.0% / 12.4 |
| Starter Medium | Before | 16.7 / 0.0% / 13.0 | 16.7 / 0.0% / 12.9 | 16.7 / 0.0% / 12.0 |
| Starter Medium | Now | 16.7 / 0.0% / 13.1 | 16.7 / 0.0% / 13.0 | 16.7 / 0.0% / 12.3 |
| Starter High | Before | 16.7 / 0.0% / 12.8 | 16.7 / 0.0% / 12.7 | 16.7 / 19.5% / 15.2 |
| Starter High | Now | 16.7 / 6.8% / 15.8 | 16.7 / 0.0% / 12.1 | 33.1 / 70.1% / 23.4 |
| District Low | Before | 16.7 / 0.0% / 13.0 | 16.7 / 0.0% / 12.3 | 16.7 / 0.2% / 13.3 |
| District Low | Now | 16.7 / 0.0% / 12.4 | 16.7 / 0.0% / 10.7 | 16.7 / 0.1% / 12.4 |
| District Medium | Before | 16.7 / 0.0% / 13.1 | 16.7 / 0.0% / 13.0 | 16.7 / 16.4% / 15.5 |
| District Medium | Now | 16.7 / 2.6% / 14.5 | 16.7 / 0.0% / 14.1 | 33.3 / 66.6% / 25.0 |
| District High | Before | 16.9 / 42.3% / 21.7 | 16.7 / 31.2% / 20.8 | 33.3 / 97.8% / 32.2 |
| District High | Now | 17.3 / 47.9% / 23.3 | 16.7 / 39.3% / 22.6 | 33.3 / 98.8% / 33.2 |

The GPU lowers its clock when it has time to spare, so GPU times of 12 to 13 ms at 60 Hz are not costs. Without the display's limit, walk / turn / busiest view in GPU ms. Compare rows with these. As absolute costs they read about a quarter high:

| | Before | Now |
|---|---|---|
| Starter Medium | 6.6 / 5.2 / 10.0 | 9.4 / 7.5 / 13.4 |
| Starter High | 12.4 / 9.4 / 18.1 | 20.7 / 15.7 / 30.9 |
| Starter High, no reflections | 12.4 / 9.4 / 18.1 | 16.7 / 12.7 / 21.6 |
| Starter High, reflections and the old filter | | 17.3 / 11.9 / 25.9 |
| District Medium | 8.6 / 8.0 / 19.1 | 16.6 / 15.0 / 24.7 |
| District High | 26.7 / 25.1 / 38.4 | 29.2 / 27.3 / 39.4 |

**High with and without reflections**, starter: 20.7 / 15.7 / 30.9 ms with, 16.7 / 12.7 / 21.6 ms without. They cost 3 to 4 ms in ordinary play and 9 ms in the busiest view.

Images in memory, MB:

| Game | Low | Medium | High |
|---|---:|---:|---:|
| Starter, before | 139.1 | 180.6 | 238.6 |
| Starter, now | 38.7 | 117.3 | 263.0 |
| District, before | 200.6 | 308.7 | 459.8 |
| District, now | 85.1 | 228.4 | 385.0 |

No preset holds a history, reflection image or shadow page that only a higher one uses. The 27.8 MB that reflections reserved on every tier (at 1080p) are now held at High only. History alone at these sizes: 33 MB at Medium, 59 MB at High. The starter's download grew from 1.26 to 1.30 MB packed, all of it for reflections. District stays at 1.11 MB. First frame after 0.8 to 0.9 s, as before.

**Safari 26.6** opened both games in a window half as wide as the screen, 735 points, so its sizes are smaller than the ones above and it gives no GPU times. Low, Medium and High hold 17 ms with no late frame in the starter, with reflections and the larger history at High. District holds it at Low and Medium. At High its busiest view takes 28 ms with 89% late frames. On Auto the starter stayed at High for a short run. District went from High to Medium after 115 seconds and held 17 ms to the end of ten minutes. A Safari window that fills the screen was not measured.

## 4. What Auto picks

**Medium in both games. It starts at High and steps down by itself**, after 18 s in the starter and 4 s in District, and the page says why. Medium then held for the rest of the ten minutes at 16.7 ms.

- With District's crowd of 120 robots Auto moved on to Low after 10 s, and Low holds 60 there. With eight copies in the yard it stays at Medium.
- The rule had to change. The old one accepted 40 frames a second and looked once, so it held High in District, where 74% of the frames of the walk were late after ten minutes.
- **What a player of this Mac notices:** the old page stayed at High in the starter, at 2702 × 1364, and held 60 except in the busiest view (19.5% late). The new page draws Medium at 2027 × 1023 with rebuilt edges. High is one click away and is remembered.

Longest frame of a change of quality in play: 16.7 to 17.6 ms when going up or from Medium to Low, the first time and later. Leaving High takes one of High's own frames, 33 to 34 ms. No black or missing frame in 12 changes per game, each frame read back.

## 5. For the controller to run on D3D12

**Not run on hardware.** CI compiled each push. Here the D3D12 file was type-checked with MinGW headers, with no error.

You already checked `Pipeline::selectViews` and the preset switching on the RTX 4090 in `c28ecd2`. These are what is left.

| Change | Command | What should be seen |
|---|---|---|
| New rows in the starter's `levels[]`: rebuilt detail at Medium and High | `./dev new ../preset-check`, then in it `./dev check --all --json` | `ok`. In the game state `rendering.temporal` should read `stock` at Low, `shared` at Medium and `supersampled` at High up to about 3.35 million pixels, `shared` above. `reflectionTechnique` reads `screen` at High and `off` below |
| Switching between the new rows | Build the project with `-DCMAKE_PROJECT_INCLUDE=<renderer>/examples/starter/review/tiers.cmake`, then `out/windows/player/playtest.exe --smoke 394 --size 1920x1080 --debug` | 394 frames, no debug message. Bytes per preset the same on every visit. From your numbers and the history sizes I expect 80.2 / 117.3 / 290.3 MB. A switch now also swaps a history |
| District's three levels in place of two, one main view that is resized with the level | `./dev district`, then `node examples/district/check.mjs out/district/player out/district-check` | The check passes at its old limits. Its frame 215 is Medium and 430 is Low now. 5 × 3 quality changes in the lap log. Enter steps High, Medium, Low |
| District's sun map is 512² unless `DISTRICT=bounce` | `DISTRICT=manual,dusk,bounce`, walk to the screen | The amber pool on the pavement as before |
| **A fix after `c28ecd2`.** `Effects::penumbra` now scales with the sun map in `raster::frame` and in District | Compare a far building shadow in District with a build from `74451af` | The same edge. Between `06150ab` and this fix the sun was four times too wide |
| A sun map that no pass reads is not drawn | `out/kit-check/player/kit-check.exe out/options-win --options --debug`, then `node examples/kit-check/check.mjs --options out/options-win` | 33 allowed, 1 refused, and `views-switched` equal to `views-alone` |
| Hills and Meridian take `raster::quality` and so the new rows | `make hills` and run it, `node --test examples/starter/recipes.test.mjs` | Hills draws as before with steadier edges. All 26 recipes pass |
| Speed | The tier replay above without `--debug` | GPU ms at Low, Medium and High to set beside 0.366 / 0.470 / 0.711 |

A change that would be a fault: a black or stretched frame after F6, F7 or F8, a trail behind the robot after a switch, or Low holding more than about 80 MB of images at 1920 × 1080.

## 6. Shadow measurements

Warm, in the same builds, without the display's limit. The clock of this GPU moved by up to 25% between equal runs. So every run is scaled by its resolve pass, which has the same work in all of them, and compared with the plain runs before and after it. The scaled plain runs agree within 5%, so a difference under about 0.5 ms is noise. GPU ms for walk / turn / busiest view.

| Sun shadows on against off | Medium | High | Depth passes in that |
|---|---|---|---|
| Starter, three 512² and four 1024² regions | 3.2 / 2.4 / 4.3 | 5.9 / 4.1 / 7.6 | 0.04 to 0.25 |
| District, three 1024² regions a view | 8.8 / 8.1 / 13.5 | 14.9 / 13.0 / 19.8 | 0.3 to 0.4, 3.8 with the crowd |
| Share of the frame, starter and District | 32–34% and 52–53% | 26–29% and 50–52% | |
| Pages in memory, starter | 3.1 MB | 16.8 MB | |

Without shadows the renderer draws its single sun map again. That pass is taken out of these numbers.

**The soft edge is most of the cost, not the depth passes.** At Medium in the starter the compact filter saves 2.7 / 1.6 / 6.0 ms and the hard one 3.6 / 2.1 / 7.0 ms. Both refuse glass, so they were compared with a build that has the soft filter and no glass. That build costs the same as the plain one. The savings in the busiest view are larger than turning the shadows off, because the soft program stays compiled then. The shader says that a compiled filter slows every receiver, and this agrees. The yard's sun is narrow, so the pictures differ by at most 20 codes in about 0.5% of the pixels. The compact filter was not judged in motion here. Compact and hard still refuse reflections, occlusion and glass.

| Local light | Medium | High | Memory |
|---|---|---|---|
| Shadow of the yard's gate spotlight, one page | 0.0 / 0.2 / 0.3 | 0.1 / 0.0 / 0.6 | 1.0 and 4.2 MB |
| The same with one point lamp, seven pages | 1.3 / 0.4 / 0.5 | 1.9 / 0.1 / 0.5 | 7.3 and 29.4 MB |
| District, a spotlight over the player, no shadow | 6.3 / 3.5 / 9.2 | 10.0 / 4.9 / 14.0 | |
| Its shadow, on top | 1.2 / 1.4 / 3.4 | 3.0 / 2.4 / 4.3 | 8.4 MB |

**Contact shade.** Neither game has a contact shadow. [Ambient occlusion](https://raysynapse.com/docs/ambient-occlusion/) is the nearest thing. At its medium quality it adds 14 / 10 / 18 ms at Medium and 27 / 22 / 22 ms at High here. It stays off.

**Bloom and glass.** The bloom pyramid takes 0.1 to 0.2 ms at Medium and 0.3 to 0.45 ms at High. The scene copy for glass takes 0.3 and 0.5 ms, and the crates drawn as glass another 0.4 to 1.0 and 0.5 to 1.5 ms. These answer the earlier checks that waited for this machine.

What is left below 16.7 ms is in part 2.

**Three flaws to start from.** All on the stock presets, in ordinary play.

1. **Nothing holds an object to the ground in shade.** District at Medium, first street, about 1.5 seconds into the walk: the robot rolls into a building's shadow and its wheels leave no mark, so it seems to float. Body shade fixes the look but not within the budget, see part 9.
2. **Teeth on the robot's body.** The yard at High: the shadow under the chin, under the belt and beside the arm ends in a saw edge that crawls while the robot turns.
3. **A ragged shadow on the ground.** District at Medium: the edge of the robot's own shadow shows spikes the size of a map texel, and the building shadows beside it end in fine steps. The yard at Medium shows it too. `77dc1a3` has worked on this since.

No step between two regions was visible on these routes.

Stills: [no contact in shade](stills/flaw-1-no-contact-in-shade-district-medium.png), [teeth under chin and belt](stills/flaw-2-teeth-under-chin-and-belt-yard-high.png), [ragged ground shadow](stills/flaw-3-ragged-ground-shadow-district-medium.png).

## 7. What failed, what was narrowed, what is left to do by hand

**A fault I shipped and then fixed.** The sun's width in the shadow pages is `Effects::penumbra` over the side of the *single* sun map, even when nothing reads that map. In `06150ab` I made that unread map smaller to save memory, and so made the sun four times wider. Far shadow edges in District were softer on `main` and on the public page until the last push. The yard hides it. I found it because District at Low was not byte-identical to `74451af`. It is now, over 40 frames. GPU times with and without the fix agree within 2%, so the District times at High and Low, taken before it, still hold. **For the shadows stage: change that map's size and you change every soft edge.** It is in the limits of the sun shadows guide.

**District Medium changed late.** I first pushed 67% there (`4222736`) and called it sharper. The scores said otherwise: level with the old picture on the walk, and 13% worse on a fast turn. It is `native` now. No independent person has watched the new presets in motion. Clips at 60 frames a second, old beside new: [the fast turn](clips/district-medium-fast-turn.webm), 60° a second, and [the walk](clips/district-medium-walk.webm).

- **Dropped:** 67% at Medium in both games, and in District two thirds rebuilt to that same size. The numbers are in the test log.
- **High misses 60 here** in District, and in the starter's busiest view. That is allowed by the brief. Auto moves off it.
- **Not a clean room.** A few of the owner's apps were open but idle. Equal runs differ by up to 25% in raw GPU time, because the clock moves. Costs are compared on a scaled clock.
- **Chrome is not installed.** Playwright's Chromium stands in.
- **The wet street in District** (`?district=wet`) draws its mirrored floor at every preset. At Medium and High the state reports `stock` there, so detail is not rebuilt in the wet street. That is the existing rule for a plain mirrored floor at native size. High then holds 663 MB of images at this screen size.
- **Checks that skipped here,** because they need Windows hardware or a capture folder: all 26 recipes compile as separate TUs on Windows (MSVC) + Slang; all recipes run on Windows RTX 4090; matched RTX 4090 capture pair; offline x64 build validates request and DXIL; Slang emits real raster and compute paths; the level sun replaces the game.json sun; WebGPU readback, depth ties, reverse, load, replay and drain (twice); and the two kit-check capture tests.

**By hand, for the owner.** Safari ran only in a window half the screen wide.

1. Open Safari, make the window fill the screen and open <https://raysynapse.com/starter/>. Play for ten minutes.
2. Read the preset and size in the top right corner. Type `JSON.stringify(game)` in the console and keep the line.
3. Do the same with District, <https://raysynapse.com/district/>.

Real touch on a phone or tablet is still open.

## 8. Commits on `main`

Mine, newest first. CI and Pages are green on `953242d` and `620231d`, with the Windows build, the new game on Windows and the SDK install job. The parked Linux job without a GPU is skipped by design. After that the public [starter](https://raysynapse.com/starter/) and [District](https://raysynapse.com/district/) drew the new presets in Chromium with no error.

| Commit | What |
|---|---|
| `953242d` | The measurements of part 9, only `docs/progress.md` |
| `620231d` | **The defaults. Revert this one** |
| `18cb67a` | Takes back `4222736`, so that one revert is enough |
| `927433f` | The sun's width fix. Keep it |
| `cae1db0`, `4222736`, `b694a6d` | Merge, the first defaults with 67% in District, the measurements and `--crowd` |
| `ae79eee` | Auto aims at 60 and keeps watching |
| `06150ab` | One preset's images and history in memory, `Pipeline::selectViews` |
| `a852cfb` | Measure presets at the size a player gets |
| `6b7252b` | Four checks that failed on macOS |

To restore the old presets: `git revert 620231d`. I built and ran that state in Chromium: both games draw the old filter at every preset, and the guide and boundary tests pass. If the API has changed since, `docs/api/index.md` will conflict. Take either side and run `node tools/digest.mjs`.

No tag, release or version was touched.

## 9. The cheaper soft filter and body shade, at `f5e0672`

Measured on 22 December 2026 on the same machine and browser. No engine code or preset was changed. The same numbers are in the [test log](https://raysynapse.com/docs/progress/#time-the-cheaper-shadow-edge-and-body-shade-on-a-macbook-air), commit `953242d`. CI and Pages are green on it, with the Windows build and the SDK install job.

**Soft filter, `73db69e` against `f5e0672`.** Warm, no display limit, scaled by the resolve pass. GPU ms saved, walk / turn / busiest view:

| | Medium | High |
|---|---|---|
| Starter | 0.8 / 0.7 / 1.4 | 1.6 / 1.3 / 2.8 |
| District | 2.5 / 2.4 / 2.6 | 4.5 / 3.7 / 4.3 |
| District without scaling | 2.0 / 1.6 / 1.9 | 3.1 / 2.4 / 3.6 |

- **District's saving is a range.** Its resolve pass itself took 1 to 5% longer in the `f5e0672` runs, which flatters the scaled row. The starter agrees both ways within 0.15 ms.
- **It is the filter.** `f5e0672` with the old filter put back costs the same as `73db69e` within the noise.
- **`77dc1a3` had made the edge dearer** after the presets were measured, by 1.6 / 1.1 / 1.5 ms in District and 0.5 / 0.4 / 0.8 in the starter at Medium. After both changes `f5e0672` is 1.3 / 1.3 / 1.0 and 0.2 / 0.2 / 0.7 ms faster than `620231d`.

**Body shade in District.** GPU ms added by `?district=shade`:

| | Walk | Turn | Walk, 120 robots | Turn, 120 robots |
|---|---|---|---|---|
| Medium | 1.9 | 1.6 | 8.1 | 10.1 |
| High | 2.7 | 2.0 | 9.8 | 11.0 |

| Walk at 60 Hz | Without | With |
|---|---|---|
| Medium, late frames, hot, no GPU timers | 0.0–0.8% | 5.8% on average in the last ten laps of ten minutes, seven of them over 5% |
| Medium, GPU time | 14.6–14.7 ms | 16.7–16.8 ms |
| High, late frames | 61–62% | 77–79% |

**Verdict: neither.** At Medium it holds 60 on a cooler machine, 0.9 to 4.3% late in the first four minutes, and slips over the 5% limit as the machine heats up. High misses 60 without it. With the crowd Medium misses either way, 66% late without it and 89% with it.

**The wheels look grounded.** First street, 1.5 seconds into the walk: [without](stills/district-medium-street-without-body-shade.png), [with](stills/district-medium-street-with-body-shade.png), [the wheels side by side](stills/district-medium-wheels-without-and-with-body-shade.png). They stand in one soft dark patch, darkest between them. I looked at four frames from 1.4 to 1.8 seconds. No person has watched it at normal speed.

**What to know before using these numbers**

- "Medium holds 60" in part 4 stands for ordinary play at `f5e0672`: 0.1% late on the walk after ten minutes on Auto. It does not stand for a player who sets Medium by hand and keeps calling the crowd. After several such minutes the walk between crowds had 10% late frames without body shade and 24.5% with it.
- With body shade, Auto went on from Medium to Low after 9 seconds in one ten-minute run. In four runs of 20 seconds it stayed at Medium.
- Not timed: body shade with `lamps` at 0 or fewer capsules, Safari, and the starter with body shade.
