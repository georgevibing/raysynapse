# Raw numbers

Written by `examples/starter/review/tiers.mjs --json`. Times in ms, `late` is the share of frames over 1.5 refresh intervals.

| Folder | What |
|---|---|
| before | Builds from `74451af`, cold and after ten minutes |
| warm | Straight after ten minutes of Auto. `old` is `74451af`, `new` the final presets, `auto` the ten minutes, `crowd` Auto with a full view |
| uncapped | Without the display's limit. `main` is the starter with reflections and the old filter, `c` and `district-a` the final presets, `d` High without reflections, `starter-a` an earlier candidate. The uncapped old builds are in `before` |
| merged | The final presets on the merged code, `wet` is District with `?district=wet` |
| switch | Changing the preset during play |
| shadow | `s` starter: 0 plain, 1 no sun shadows, 2 one lamp page, 3 lamp and point pages, 4 occlusion, 6 glass crates. `d` District. The number after the letter is the order. Ignore `f`: `filter` replaces it |
| filter | Starter at Medium: 0 plain, 5 hard, 7 compact, 8 soft without glass |
| safari | Safari 26.6 in a window half the screen wide. `webkit` is Playwright's WebKit |
| district-medium | **The final Medium in District.** `w-` straight after ten warm minutes: `native` is final, `fixed` is 67%, `base` is `74451af`. `c-` cold, `u0` to `u5` without the display's limit. `u0-final-district` to `u3-fixed-district` compare the sun width before and after its fix |
| shadow-district-medium | Shadow costs of the final Medium in District. In `shadow`, District at Medium is the dropped 67% version. High there still holds |
| soft-filter | `s` starter and `d` District, no display limit: `old` is `73db69e`, `new` is `f5e0672`, `mixed` is `f5e0672` with the old filter. `x` District and `y` starter at Medium: `base` is `620231d` |
| body-shade | All at `f5e0672` in District. `d` no display limit, compare with the `new` runs in `soft-filter`. `c` 60 Hz with GPU timers, `n` without them. `w` the walk alone for ten minutes, `-laps` has late frames for each lap. `t` ten minutes with the crowd in every lap. `a` and `b` ten minutes on Auto and the runs after it. `e` short runs on Auto |

District at Medium in `warm`, `uncapped` and `merged` is the dropped 67% version. `safari/district-warm-final.json` and `safari/district-medium-final.json` are the final one.
