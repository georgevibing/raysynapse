# Indirect light on a MacBook Air

22 December 2026 · Engine `d157262` · MacBook Air, Apple M5 with a 10-core GPU, 32 GB, macOS 26.6 (25G72), mains power, 60 Hz screen · Playwright’s Chromium 160, WebGPU over Metal · Browser player only. Nothing here was run on Direct3D 12.

*Probes* is `DiffuseLight::probes`. *Traced contact* is `OcclusionQuality::traced`, which needs probes. *Late* means a frame took longer than 1.5 screen refreshes, 25 ms. The limit is 5% late frames on the walk after ten minutes.

## 1. Verdict

| | Starter | District |
|---|---|---|
| **Medium** | **neither** | **neither** |
| **High** | **neither** | **neither** |

High misses 60 without indirect light, so nothing added to it can pass. At Medium both games hold 60 without indirect light and lose it with probes alone. Both techniques stay off by default.

| Late frames on the walk, 60 Hz, no GPU timers | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Starter, Medium | 0% (1 min) | 37–39% (2.5 min) | 100% (0.6 min) |
| District, Medium | 0% (one lap) | 77–78% (2.5 min) | 100% (1 min) |
| Starter, High | 55% (1 min) | 100% (0.6 min) | 100% (one lap) |
| District, High | 11–44% (2.5 min) | 100% (one lap) | 100% (one lap) |

No valid ten-minute run was needed. Every setting with indirect light was many times over the limit in a short run, and the share of late frames did not fall from lap to lap.

## 2. Milliseconds left or over

GPU time on the walk, warm machine, against the 16.7 ms of one refresh. Minus means over.

| | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Starter, Medium | 6.2 | −2.1 | −24.4 |
| District, Medium | 6.6 | −5.0 | −33.2 |
| Starter, High | −4.6 | −18.8 | −59.0 |
| District, High | −1.2 | −16.9 | −72.3 |

The median has to be a few milliseconds below 16.7 to hold 60, because some frames of the walk cost more than the median.

## 3. Cost

No display limit, warm machine, three runs of each taking turns, median of the three. The numbers are not scaled by the resolve pass as earlier logs do: with traced contact on, the GPU works on both at once and that pass takes up to 1.8 times as long, so scaling would hide part of the cost. District’s busiest view has its crowd of 120 robots.

### Starter, Medium · 2027 × 1023, 3 runs of each

| GPU ms, median / p95 | Off | Probes | Probes and traced | Probes add | Traced adds |
|---|---:|---:|---:|---:|---:|
| Walk | 10.5 / 12.8 | 18.8 / 22.5 | 41.1 / 47.5 | 8.2 | 22.3 |
| Turn | 8.6 / 10.3 | 15.7 / 18.9 | 33.9 / 41.9 | 7.1 | 18.2 |
| Busiest view | 10.6 / 13.2 | 20.8 / 25.8 | 49.1 / 56.5 | 10.2 | 28.3 |
| Spread of the runs on the walk | 10.4–10.7 | 18.5–19.4 | 41.0–41.8 | | |

| Left below 16.7 ms | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Walk | 6.2 | −2.1 | −24.4 |
| Turn | 8.1 | 1.0 | −17.2 |
| Busiest view | 6.1 | −4.1 | −32.4 |

| Pass, mean GPU ms, walk / turn / busy | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Camera, reads the probes | 6.2 / 4.6 / 6.5 | 12.9 / 10.1 / 13.6 | 15.2 / 12.7 / 16.5 |
| Traced contact, rays and filter | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 17.0 / 11.7 / 21.2 |
| Shadow pages | 0.1 / 0.1 / 0.3 | 1.2 / 1.2 / 2.8 | 1.1 / 1.1 / 2.7 |
| Sunlit surfaces for the probes | 0.0 / 0.0 / 0.0 | 0.3 / 0.3 / 0.1 | 0.3 / 0.3 / 0.1 |
| Probe update | 0.0 / 0.0 / 0.0 | 0.4 / 0.3 / 0.2 | 0.5 / 0.7 / 0.2 |
| Temporal resolve | 3.8 / 3.3 / 3.5 | 3.7 / 3.3 / 3.5 | 4.7 / 4.9 / 4.8 |
| Bloom | 0.2 / 0.2 / 0.2 | 0.2 / 0.2 / 0.2 | 2.4 / 1.9 / 3.5 |

### Starter, High · 2702 × 1364, 3 runs of each

| GPU ms, median / p95 | Off | Probes | Probes and traced | Probes add | Traced adds |
|---|---:|---:|---:|---:|---:|
| Walk | 21.3 / 25.0 | 35.5 / 40.3 | 75.7 / 86.5 | 14.3 | 40.1 |
| Turn | 18.1 / 22.3 | 30.2 / 38.3 | 60.2 / 79.6 | 12.0 | 30.1 |
| Busiest view | 27.2 / 31.7 | 41.9 / 54.9 | 90.6 / 106.4 | 14.7 | 48.6 |
| Spread of the runs on the walk | 20.9–21.4 | 34.1–35.7 | 74.6–76.7 | | |

| Left below 16.7 ms | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Walk | −4.6 | −18.8 | −59.0 |
| Turn | −1.4 | −13.5 | −43.5 |
| Busiest view | −10.5 | −25.2 | −73.9 |

| Pass, mean GPU ms, walk / turn / busy | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Camera, reads the probes | 10.2 / 8.2 / 11.1 | 22.5 / 18.4 / 23.9 | 26.7 / 22.0 / 27.5 |
| Traced contact, rays and filter | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 29.5 / 21.1 / 38.2 |
| Shadow pages | 0.1 / 0.1 / 0.3 | 1.1 / 1.1 / 2.8 | 0.9 / 0.8 / 2.6 |
| Sunlit surfaces for the probes | 0.1 / 0.0 / 0.0 | 0.3 / 0.2 / 0.1 | 0.4 / 0.2 / 0.1 |
| Probe update | 0.0 / 0.0 / 0.0 | 0.5 / 0.6 / 0.2 | 0.6 / 1.1 / 0.4 |
| Temporal resolve | 6.3 / 5.9 / 6.2 | 6.5 / 6.1 / 6.4 | 9.8 / 9.2 / 8.7 |
| Bloom | 0.4 / 0.4 / 0.3 | 0.4 / 0.4 / 0.3 | 3.7 / 2.7 / 4.3 |

### District, Medium · 2027 × 1023, 3 runs of each

| GPU ms, median / p95 | Off | Probes | Probes and traced | Probes add | Traced adds |
|---|---:|---:|---:|---:|---:|
| Walk | 10.1 / 13.2 | 21.7 / 28.4 | 49.9 / 60.0 | 11.6 | 28.2 |
| Turn | 9.9 / 11.9 | 20.7 / 24.8 | 49.0 / 57.5 | 10.8 | 28.3 |
| Busiest view | 18.3 / 20.8 | 29.6 / 37.4 | 59.1 / 70.0 | 11.3 | 29.5 |
| Spread of the runs on the walk | 10.1–10.1 | 21.5–21.8 | 48.4–52.3 | | |

| Left below 16.7 ms | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Walk | 6.6 | −5.0 | −33.2 |
| Turn | 6.8 | −4.0 | −32.3 |
| Busiest view | −1.6 | −12.9 | −42.4 |

| Pass, mean GPU ms, walk / turn / busy | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Camera, reads the probes | 5.4 / 5.3 / 8.7 | 12.8 / 12.5 / 16.8 | 15.3 / 15.4 / 20.9 |
| Traced contact, rays and filter | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 23.0 / 22.8 / 24.2 |
| Shadow pages | 0.3 / 0.2 / 3.7 | 4.3 / 3.6 / 6.1 | 4.4 / 3.8 / 6.6 |
| Sunlit surfaces for the probes | 0.0 / 0.0 / 0.1 | 0.1 / 0.0 / 0.1 | 0.0 / 0.0 / 0.1 |
| Probe update | 0.0 / 0.0 / 0.0 | 0.4 / 0.4 / 0.9 | 0.4 / 0.4 / 1.0 |
| Temporal resolve | 4.2 / 4.1 / 3.4 | 4.2 / 4.1 / 3.6 | 7.0 / 7.1 / 4.3 |
| Bloom | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 |

### District, High · 2702 × 1364, 3 runs of each

| GPU ms, median / p95 | Off | Probes | Probes and traced | Probes add | Traced adds |
|---|---:|---:|---:|---:|---:|
| Walk | 17.9 / 20.5 | 33.6 / 39.2 | 89.0 / 98.4 | 15.7 | 55.4 |
| Turn | 16.8 / 20.1 | 34.9 / 40.6 | 89.2 / 100.1 | 18.1 | 54.3 |
| Busiest view | 23.0 / 25.5 | 38.8 / 44.9 | 87.8 / 103.6 | 15.7 | 49.0 |
| Spread of the runs on the walk | 17.5–18.1 | 33.2–34.3 | 83.6–92.1 | | |

| Left below 16.7 ms | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Walk | −1.2 | −16.9 | −72.3 |
| Turn | −0.1 | −18.2 | −72.5 |
| Busiest view | −6.3 | −22.1 | −71.1 |

| Pass, mean GPU ms, walk / turn / busy | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Camera, reads the probes | 8.8 / 8.7 / 10.7 | 21.1 / 22.3 / 23.2 | 26.9 / 27.7 / 30.0 |
| Traced contact, rays and filter | 0.0 / 0.0 / 0.0 | 0.0 / 0.0 / 0.0 | 38.0 / 38.3 / 35.5 |
| Shadow pages | 0.3 / 0.3 / 3.2 | 3.9 / 4.1 / 6.0 | 4.2 / 4.6 / 6.6 |
| Sunlit surfaces for the probes | 0.1 / 0.1 / 0.1 | 0.1 / 0.1 / 0.1 | 0.1 / 0.1 / 0.2 |
| Probe update | 0.0 / 0.0 / 0.0 | 0.4 / 0.4 / 0.4 | 0.4 / 0.4 / 0.5 |
| Temporal resolve | 7.1 / 6.8 / 6.1 | 7.0 / 7.2 / 6.4 | 12.4 / 12.0 / 8.5 |
| Bloom | 0.5 / 0.4 / 0.3 | 0.4 / 0.4 / 0.3 | 5.0 / 4.5 / 4.8 |

### Memory, start and download

| | Off | Probes | Probes and traced |
|---|---:|---:|---:|
| Starter, Medium · Longest frame on the GPU, ms | 14.8 | 28.0 | 63.6 |
| Starter, Medium · Frames over 25 ms on the GPU, each run | 0, 0, 0 | 7, 6, 2 | 277, 277, 277 |
| Starter, Medium · Images, MB | 129.8 | 129.8 | 129.8 |
| Starter, Medium · Buffers, MB | 48.4 | 82.7 | 107.5 |
| Starter, Medium · First frame, ms | 1233 | 1411 | 1515 |
| Starter, Medium · Download, MB unpacked / packed | 6.4 / 1.4 | 8.4 / 1.8 | 11.2 / 2.3 |
| Starter, High · Longest frame on the GPU, ms | 33.3 | 56.8 | 115.5 |
| Starter, High · Frames over 25 ms on the GPU, each run | 58, 53, 59 | 299, 305, 299 | 296, 296, 296 |
| Starter, High · Images, MB | 263.0 | 263.0 | 263.0 |
| Starter, High · Buffers, MB | 74.4 | 108.7 | 152.9 |
| Starter, High · First frame, ms | 1228 | 1480 | 1477 |
| Starter, High · Download, MB unpacked / packed | 6.4 / 1.4 | 8.4 / 1.8 | 11.2 / 2.3 |
| District, Medium · Longest frame on the GPU, ms | 23.5 | 42.7 | 79.7 |
| District, Medium · Frames over 25 ms on the GPU, each run | 0, 0, 0 | 836, 825, 867 | 1152, 1132, 1135 |
| District, Medium · Images, MB | 228.4 | 228.4 | 228.4 |
| District, Medium · Buffers, MB | 516.4 | 550.7 | 577.1 |
| District, Medium · First frame, ms | 1077 | 1335 | 1365 |
| District, Medium · Download, MB unpacked / packed | 13.3 / 1.5 | 13.3 / 1.5 | 13.3 / 1.5 |
| District, High · Longest frame on the GPU, ms | 29.0 | 50.9 | 114.6 |
| District, High · Frames over 25 ms on the GPU, each run | 54, 28, 29 | 567, 567, 567 | 565, 565, 565 |
| District, High · Images, MB | 385.0 | 385.0 | 385.0 |
| District, High · Buffers, MB | 550.5 | 584.7 | 630.5 |
| District, High · First frame, ms | 1068 | 1336 | 1417 |
| District, High · Download, MB unpacked / packed | 13.3 / 1.5 | 13.3 / 1.5 | 13.3 / 1.5 |

- Probes take 34 MB of buffers. Traced contact takes 25 MB more at Medium and 44 to 46 MB at High.
- District’s columns show the same download because the build timed here stages both techniques at once. Traced contact is 0.3 MB of it compressed. The page on the site leaves those shaders out and stays at 1.2 MB, see part 7.

### A still view, before and after the probes stop updating

GPU ms, median of three runs, Medium.

| | Before | After 480 quiet frames |
|---|---:|---:|
| Light room, off | 5.6 | 4.6 |
| Light room, probes | 13.3 | 14.4 |
| Light room, probes and traced | 32.7 | 42.8 |
| Starter, off | 10.4 | 9.8 |
| Starter, probes | 18.0 | 18.1 |
| Starter, probes and traced | 37.8 | 38.7 |

Resting saves nothing a player would feel. In the light room the update itself goes from 0.3 ms (0.6 with traced contact) to none. The rest of the frame got slower for another reason, probably the clock the system picks. In the starter and District the probes never rest, because a posed robot is near.

## 4. Long frames

Traced contact makes **nearly every** frame long. It does not cause single spikes here. At Medium the longest frame took 63.6 ms of GPU time in the starter, where the median of the busiest view is 49.1. In District it was 79.7 against 59.1. The one 45 ms frame seen on the RTX 4090 did not show up as a separate event.

At 60 Hz the longest frame on the walk at Medium was 67.7 ms in the starter and 100.6 ms in District with traced contact, 34.4 and 51.1 ms with probes alone, and 17.7 ms with both off.

## 5. Picture on Metal

`kit-check --indirect --web` ended without a `FAIL` or a validation error. It printed 144 lines that start with `ok`, one more than the 143 of the RTX 4090 run. That run’s list is not in the repository, so the extra line cannot be named. The readings match the test log: all known misses of the probes are the same, and settling after the lamp moves took 29 frames against 28. The output is in [raw/kit-check-indirect.txt](raw/kit-check-indirect.txt).

A player would notice these in motion:

1. **Blotches on a moving block. Probes alone, and with traced contact.** Dark, hard-edged spots cover its faces while it slides and clear about 0.1 seconds after it stops. The older technique stays clean. The engine before `d157262` (`0efdac3`) draws them too. kit-check misses this, as it measures only the settled picture. This is the worst of the four. [Clip](clips/room-front.webm). Rows below: older technique, probes, probes and traced.

![A white block slides through the light room in six steps. With probes its faces fill with dark blotches](stills/blotches.jpg)

2. **A trail on the wall. Traced contact.** A hard rounded outline and a dark rectangle follow the block across the green wall. Faint smears stay on the floor for at least 0.4 seconds. [Clip](clips/room-behind.webm).

![The same block from behind. With traced contact a rounded outline follows it on the wall](stills/trail.jpg)

3. **Lines behind the robot’s wheels. Traced contact, District in shade.** The first is up to 18 codes darker than the street, the next about 7, 5 and 3. [Clip](clips/district-street.webm).

![The robot from behind on a shaded street. With traced contact, short dark lines follow each wheel](stills/district-wheels.jpg)

4. **A patch in the robot’s shadow. Probes, starter.** A darker area with a hard edge crosses the shadow as the robot nears a crate, up to 25 codes darker in blue.

![The robot’s shadow beside a crate. With probes a darker rectangle appears inside it](stills/starter-patch.jpg)

Of the known flaws, the bright single pixels and the ring beside the sphere did not stand out in motion. Characters cast no traced shadow, as expected. Without traced contact the sphere in the light room has no shadow and seems to float. No light visibly passed through a wall.

What gets better: bounce light tints shaded streets and walls in a believable way, and traced contact puts the sphere and the blocks on the floor. See [the street](stills/district-street.jpg), [the yard](stills/starter-yard.jpg) and every light room camera in [stills/light-room](stills/light-room). `old` is one press of 6, `probes` two, `traced` three.

## 6. What to make cheaper first

1. **Reading the probes in the camera pass.** This is the largest part of the cost of probes: 6.7 ms of 8.2 in the starter and 7.4 of 11.6 in District, on the walk at Medium. Every pixel blends eight probes and tests four stored planes for each.
2. **Shadow pages with probes on.** They go from 0.3 to 4.3 ms in District and from 0.1 to 1.2 in the starter. The reason was not found.
3. **The traced pass**, only after the first two. It takes 17 to 24 ms at Medium by itself, more than a whole refresh. It would have to be several times cheaper to fit.

Updating the probes takes 0.4 ms. It is not worth work.

For District at Medium, probes need to cost at least 5 ms less than their 11.6. The moving blotches need a fix before either could be a default on any machine.

## 7. What failed, was skipped or needs you

- **The first ten-minute run was wrong.** It showed the starter passing at Medium with probes. A lap of the starter’s walk in `tiers.mjs --minutes` is one and a half squares, so the robot drifts to the edge of the yard and looks at an almost empty view. [Picture](stills/tool-drift.jpg): top row the old walk after each lap, bottom row laps that end where they began. The numbers here use closed laps of 480 frames. The raw files `starter-near-minutes`, `starter-steady-*`, `starter-after-*` and `starter-laps-*` come from the drifting walk and must not be used. The tool in the repository still has this flaw. No table in the test log depends on it. One raw file on the branch `report/macbook-presets` does, `raw/before/starter-warm.json`.
- **Ten-minute runs** were skipped for the reason in section 1.
- **The page on the site cannot show traced contact.** Its eight extra cameras add 1.2 MB of shaders to `game.data`. That broke the test that keeps the file under 10 MiB, where 0.16 MB was left. The limit was kept. The web build leaves the shaders out, and `?district=traced` draws probes alone there and reports `tracedContact: false`. The desktop build has them. For the browser, run `emcmake cmake -S examples/district -B out/district-traced -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel -DDISTRICT_TRACED=ON`, then `cmake --build out/district-traced`. If you want it on the site, raise the limit in `website/site.test.mjs` and change the default in `examples/district/CMakeLists.txt`.
- **Safari** was skipped, as no setting passed. To look at the probes yourself, open `https://raysynapse.com/district/?district=probes` in Safari, choose Medium and walk down a shaded street.
- **Direct3D 12** has not run the District change.
- **Not a quiet machine.** A music player used about one and a half processor cores throughout. Compilers ran during District’s High run without indirect light.
- **A person has not judged the picture at normal speed.** It was judged from captured frames at 30 a second. Please watch the three clips.
- `raw/review-tool.patch` holds the additions to the review tool that were used here and not committed: names for compute passes, buffer memory, still views, the light room, closed laps.

## 8. Commits on `main`, newest first

| Commit | What | CI and Pages |
|---|---|---|
| `9fb3eed` | Time indirect light on a MacBook Air: the test log section, the guide and roadmap lines, `DISTRICT=traced` | Both passed on 22 December 2026 |

`d157262`, the commit under it, is the engine that was timed. It came from another session.
