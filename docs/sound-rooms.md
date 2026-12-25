# Echo and walls

A cave answers, a corridor rings and a voice behind a closed door is dull. Mark the rooms of your level and sounds in them get an echo that blends as the player walks through. Tell the mixer what stands between a sound and the player, and it muffles the sound by itself.

## Use it

### Give rooms an echo

Name the boxes of your level that echo. Do it once when the level loads:

```cpp
sounds.rooms({
    {.at = {0, 2, 0}, .half = {6, 3, 6}, .room = {.seconds = .6f, .size = 6}},                          // A room.
    {.at = {30, 5, 0}, .half = {15, 8, 20}, .room = {.seconds = 3, .volume = .4f, .treble = 3500, .size = 30}}, // A cave.
});
```

`at` is the centre and `half` goes from there to the sides, in metres. `turn` turns the box around the vertical axis. `blend` is how many metres before the box the echo begins, 2 unless you say so. Where boxes overlap the last one counts.

| `Room` option | Meaning | Living room | Corridor | Hall | Cave |
|---|---|---|---|---|---|
| `seconds` | Until the echo has died away | 0.5 | 1.2 | 2.2 | 3.5 |
| `volume` | Next to a near sound | 0.15 | 0.3 | 0.35 | 0.45 |
| `treble` | Hertz that die twice as fast | 3000 | 6000 | 4500 | 3500 |
| `size` | Metres from wall to wall | 5 | 8 | 25 | 30 |

A second value is the echo outside of all boxes, for example of a forest: `sounds.rooms(zones, {.seconds = 1.5f, .volume = .08f})`. Set `.space = {.echo = 0}` for a sound that should stay dry.

### Muffle what is behind walls

The mixer does not know your level, so it asks. Answer with how much of the way is blocked, from 0 to 1:

```cpp
sounds.walls([&](const vec3& from, const vec3& to) {
    return sound::Barrier{.direct = level.blocked(from, to) ? 1.f : 0.f};
});
```

Use the ray test of your physics, or [`stage.pick`](recipes/echo-and-walls.md). `Barrier` has two more values:

- **`echo`** is how much of the echo is blocked. Use 0 behind a pillar and 1 when the sound is in another closed room.
- **`through`** is a place that the sound passes on its way, for example an open door. It is then heard from there.

`Muffle`, the second value of `walls`, sets how dull and how quiet a wall makes a sound, and how often you are asked.

## Cost

- **Processor.** The echo takes 0.04 ms of every 21 ms, for any number of sounds. It stops when nothing echoes.
- **Your rays.** Each sound within reach is asked about every 0.15 seconds, and at most 8 of them in a frame. A sound that starts is asked about at once.
- **Memory.** 0.6 MB, also when there are no rooms.

## Limits

- **One echo at a time.** It is that of the place where the player is. A sound in a cave has no cave echo for a player outside.
- **Only places echo.** Music and menus have no place, so they stay dry.
- **Boxes.** For a round or winding cave use several that overlap.
- **Walls do not find a way around.** `through` is a place that you name.
- **No recorded rooms.** Impulse responses are not supported.

## When it fails

- **There is no echo.** `state().echo` is 0 outside of every zone. Zones use metres in the world and `half` is half of the size.
- **Everything is muffled.** The ray hits the source or the player. Start it a little outside of both, or leave them out of the test.
- **Muffling comes late.** Lower `Muffle::every` and `Muffle::glide`, or raise `most` with many sounds.
- **`A zone has a place or a size that is not a number`.** That zone was left out.
- **The game stutters.** The question is slow. Test against simple shapes, not against every triangle.

[Compiled example](recipes/echo-and-walls.md) · [How this was measured](progress.md#echo-and-walls) · [How it works](engineering/how-it-works.md#echo-and-walls)
